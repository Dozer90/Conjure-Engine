# Conjure Engine - Agent Guide

Conjure is a production-grade, data-oriented 2D/3D game engine in C++20 with a C# scripting
layer, an AI-controllable editor and a standalone runtime. This file is the entry point for
every AI agent (and human) working in the repository. Read it fully before touching code.

## 1. Where things are

| Need | Read |
|---|---|
| Customer requirements | `docs/DESIGN_DOC.md` |
| Overall architecture, module map, wave plan | `docs/ARCHITECTURE.md` |
| Per-area designs (ECS, renderer, scripting, editor, assets, loop, modules, testing) | `docs/design/*.md` |
| Code style (authoritative) | `docs/CODE_STYLE.cpp` |
| Engineering conventions (naming, headers, errors, tests, CMake, git) | `docs/CONVENTIONS.md` |
| Create with Conjure (for people making games with Conjure: the editor, C# scripting, how-tos; no C++) | `docs/api/`, start at `docs/api/index.md` |
| Learn the Source (🛠, the engineering handbook, for people working in the source; the only home for C++, with each module's C++ guides in `docs/handbook/<scope>/<module>/guides/`) | `docs/handbook/`, start at `docs/handbook/index.md` |
| Documentation system (two sets, badges, alert boxes, page templates, checks) | `docs/design/16_documentation.md` |
| How to write and check a Create with Conjure page, a C++ guide or a handbook page | `.claude/skills/write-docs/SKILL.md` |
| How to build and test | `.claude/skills/build-and-test/SKILL.md` |
| How to add a module | `.claude/skills/add-engine-module/SKILL.md` |
| How to add a component | `.claude/skills/add-component/SKILL.md` |
| Review checklist before every commit | `.claude/skills/code-review-checklist/SKILL.md` |
| Driving the editor as an agent | `.claude/skills/editor-ai-control/SKILL.md`; every command with its arguments and result: `.claude/skills/editor-ai-control/commands.md` (generated from `docs/generated/editor_protocol.json` by `python tools/generate_agent_skills.py`; after `conjure_editor_tests --conjure-update-golden` rewrites the dump, rerun `python tools/generate_agent_skills.py` and commit both in the same commit (CTest `agents.skills_up_to_date`)); C++ guide `docs/handbook/editor/editor/guides/ai-protocol.md` |
| Benchmarks (harness, scenarios, thresholds, how to run them) | `tests/benchmarks/README.md`, `docs/handbook/development/testing-and-benchmarks.md` (Benchmarks) |
| Golden images (cases, references, how to regenerate them) | `tests/golden/README.md`, `docs/handbook/development/testing-and-benchmarks.md` (GPU golden images) |
| Module internals | `engine/src/<module>/README.md` |
| Which design note covers a topic | `docs/ARCHITECTURE.md` section 10 |
| Console-portability rules for new code | `docs/CONVENTIONS.md` section 9 |

## 2. Non-negotiable rules

1. **Never read or copy code from outside this repository on the local machine.** Public
   documentation of third-party libraries on the web is fine.
2. **Production quality only.** No stubs left behind, no `TODO` without an issue reference, no
   commented-out code, no "temporary" hacks. If something cannot be finished, say so explicitly in
   your report instead of hiding it.
3. **Follow `docs/CODE_STYLE.cpp` and `docs/CONVENTIONS.md` exactly.** snake_case types and
   functions, camelCase locals, `m` prefix members, ALL_CAPS constants, braces always, early-out,
   120 columns max, every variable initialised, one declaration per line.
4. **Engine code never throws.** Use `conjure::core::result<T>` / `status` and `CONJURE_ASSERT`.
5. **Every module ships tests** (`tests/<module>/`), every public type is covered, tests are
   headless (null backends) and build under the warning set of `cmake/ConjureWarnings.cmake`. MSVC: `/W4
   /permissive-` plus the extra `/w1`/`/we` warnings listed there, with C4201, C4251 and C4275 disabled and
   `SYSTEM` headers at `/external:W0`. GCC and Clang: `-Wall -Wextra -Wpedantic -Wshadow -Wnon-virtual-dtor
   -Wold-style-cast -Wcast-align -Wunused -Woverloaded-virtual -Wconversion -Wsign-conversion -Wnull-dereference
   -Wdouble-promotion -Wformat=2 -Wimplicit-fallthrough`, and on GCC also `-Wmisleading-indentation
   -Wduplicated-cond -Wduplicated-branches -Wlogical-op`. `CONJURE_WARNINGS_AS_ERRORS` (ON by default) adds `/WX`
   and `-Werror`.
6. **Warnings are errors.** Do not disable a warning to make a build pass; fix the code. If a
   third-party header is at fault, include it through the `SYSTEM` mechanism already in place.
7. **Build and run the tests before reporting done.** `python tools/build.py --test` (add
   `--preset <name>` to pick a configuration). A report that says "should compile" is a failure.
8. **Review before commit.** Run the checklist in `code-review-checklist`. Commits must build
   and pass tests on their own.
9. **No globbing in CMake, no new third-party dependencies** without updating
   `third_party/CMakeLists.txt` or a file it includes (`jxl.cmake`) with a pinned tag, commit or archive SHA-256
   and a `conjure::thirdparty::` alias, and its licence notice (`conjure_third_party_notice()` beside the pin; the
   configure fails without it only for a declaration in `third_party/CMakeLists.txt` itself, so an included file
   needs tests that check its notices, as `tests/third_party` does for `jxl.cmake`; then
   `python tools/third_party_notices.py --build-dir <tree>`; CTest `notices.up_to_date` fails until then).
10. **Platform code stays behind backends.** No `#ifdef _WIN32` outside `platform_detect.h` and
    backend implementation files. Everything must build on Windows, Linux and macOS.
11. **Never change a test's conditions, workload or environment to make it pass.** Fixing broken setup or a
    harness bug is allowed; say so plainly in the commit and the report.
12. **Absolutely no code goes into the engine that is not for game creation.** The engine is `engine/`: the runtime, the
    editor and its protocol commands and settings, and any C++ tool that links their libraries. Screenshot creation is
    not game creation, and neither is anything else that exists only for the docs or for tooling: docs, screenshot and
    other tooling lives outside the engine sources and links nothing from them. Editor features that produce something
    to help the person making the game count as game creation (asset previews, thumbnails, the UI previews); code that
    only produces output for the docs or for tooling does not. Null backends count too: they serve headless runs (the
    headless editor and its automation, exports), not only tests. Tests and CI are not engine code. They may use any
    engine API, but no new code goes into `engine/` only to serve them; test helpers live in `tests/support/`. Before
    adding engine or editor code, name the game maker's use for it; if there is none, it does not go in.

## 3. Repository layout

```
engine/include/conjure/<module>/   public headers           engine/src/<module>/   implementation
editor/                            conjure_editor           runtime/               conjure_runtime
managed/                           C# SDK + templates       tests/<module>/        doctest tests
samples/                           sample projects          tools/                 build.py, scripts
samples/feature_test/              the everything scene, replayed from commands/build_feature_test.json
third_party/                       pinned dependencies      cmake/                 build helpers
docs/                              design + conventions     .claude/skills/        agent skills
```

Modules (dependency order; `CONJURE_ENGINE_MODULES` in `engine/CMakeLists.txt`, then the `runtime/` executable):
`core -> ecs, platform, rhi, assets, audio, modules -> scene, renderer, physics, scripting -> engine -> bindings (when
scripting is built) -> editor, runtime`.

## 4. Working on a module

1. Read `docs/ARCHITECTURE.md`, the module's design doc in `docs/design/`, and the README of
   every module you depend on.
2. Public headers go in `engine/include/conjure/<module>/`; everything else in
   `engine/src/<module>/`. Register files explicitly in the module's `CMakeLists.txt`
   (`conjure_add_module`).
3. Write the tests alongside the code in `tests/<module>/test_<header>.cpp`, one file per public
   header, registered with `conjure_add_test_module(<module> SOURCES ...)` from
   `cmake/ConjureTesting.cmake`. Every file opens with `#include "conjure/testing/doctest.h"` and
   `TEST_SUITE("<module>/<header>")`; cases are named `"<type> - <behaviour>"` and are unique per
   executable (each one is its own CTest entry). The support library (`tests/support`, namespace
   `conjure::testing`) provides `log_capture`, `expect_assert` / `CONJURE_CHECK_ASSERTS`,
   `memory_guard`, `allocation_scope` / `CONJURE_CHECK_NO_ALLOCATIONS`, `temp_directory`,
   `CONJURE_REQUIRE_OK` / `CONJURE_CHECK_ERROR`, `CONJURE_REQUIRE_NOT_NULL` (a pointer the case
   goes on to use), `CONJURE_CHECK_APPROX` and
   `CONJURE_TEST_REQUIRE(precondition::...)`; see `docs/CONVENTIONS.md` section 6. Aim for
   behaviour coverage: construction, happy path, failure path, edge cases, threading where relevant.
4. Build the Debug preset and run the tests. Fix every warning. Run `python tools/check_style.py
   --tests-mirror-headers` (also the CTest entry `style.check`); it must report zero findings.
5. Update `engine/src/<module>/README.md`.
6. Run the review checklist, then commit with a `module: summary` subject.

When several agents work in parallel, each owns one module directory and its test directory.
Never edit another module's files; if you need an API change there, write it down in your report.

Concurrent builds must use separate build directories: pass `--build-dir build/<your-name>` to
`tools/build.py` (for example `python tools/build.py --build-dir build/core_math --target
conjure_core_math_tests --test -R core_math`; add `--no-configure` on later runs).

Private build directories are temporary: a full Debug tree is 11 to 13 GB, and stale ones once filled 360 GB.
Reuse the same names across rounds of parallel work instead of inventing new ones. Whoever creates a private
directory removes it once no further round will use it (an agent that starts other agents removes theirs too):
`python tools/prune_builds.py <name> ... --delete`. `python tools/prune_builds.py` on its own lists every build
tree with its size, its last change and what `--delete` would do. Use `--older-than <days>` or `--all` only when
no one else is building: on Linux and macOS the tool cannot tell that a tree is in use (on Windows it leaves a
tree untouched while a file in it is open or a program runs from it). It removes only directories directly under
`build/` that hold the `CMakeCache.txt` of an out-of-source build configured on this host, never follows a link,
and keeps the presets' binary directories unless `--include-presets` is given.

## 5. Build configurations

| Configuration | Purpose |
|---|---|
| `Debug` | no optimisation, asserts, editor |
| `Development` | optimised + debug info, asserts, editor, profiling |
| `Distribution` | shipping: no asserts, no editor, no dev tooling |

`python tools/build.py` builds the host's Debug preset by default (`windows-msvc-debug`, `linux-gcc-debug`,
`macos-debug`); a configure without a preset falls back to Development (`cmake/ConjureConfigs.cmake`).

Options: `CONJURE_WITH_RENDERER/PHYSICS/AUDIO/SCRIPTING`, `CONJURE_BUILD_EDITOR/RUNTIME/TESTS/
BENCHMARKS/SAMPLES/MANAGED`, `CONJURE_RHI_D3D12/VULKAN`, `CONJURE_ENABLE_ASAN/UBSAN/TSAN`,
`CONJURE_WARNINGS_AS_ERRORS`, `CONJURE_PLATFORM_GLFW`, `CONJURE_PHYSICS_CROSS_PLATFORM_DETERMINISTIC`,
`CONJURE_TEST_GOLDEN_IMAGES`, `CONJURE_PRECOMPILED_HEADERS`, `CONJURE_UNITY_BUILD`.
The last two speed up local builds and are OFF by default and in every preset, so the default build still proves that
each source file includes what it uses; only the nightly `unity-build-windows` leg turns them on.
`CONJURE_PRECOMPILED_HEADERS` precompiles, privately, the standard headers of `CONJURE_PRECOMPILED_HEADER_LIST` (edit it
in `cmake/ConjureModule.cmake` from `tools/header_audit.py --pch-candidates`; a `-D` value is ignored) for each engine
library, and those plus `conjure/testing/doctest.h` for each test program; the header self-check never uses one.
`CONJURE_UNITY_BUILD` compiles each engine library as batched unity translation units: a file-local name two sources
share gets its file's name as a prefix, and a source that cannot join a batch (every one that includes `<windows.h>`)
gets SKIP_UNITY_BUILD_INCLUSION with a comment. Only the Windows batches are checked; on Linux and macOS the configure
warns when it is ON.
Presets live in `CMakePresets.json`; `tools/build.py` wraps them and sets up MSVC on Windows.
Configure Windows trees only through `tools/build.py`: a tree configured from a shell without the MSVC environment
(a bare `cmake --preset`) caches empty compiler flags and is refused at configure time; repair it with
`python tools/build.py --preset <preset> --build-dir <tree> --configure-only -- --fresh <its -D options again>`.

## 6. Definition of done (per task)

- [ ] Builds in Debug with warnings as errors on the host platform.
- [ ] All tests pass (`ctest`), new behaviour has tests, no test is skipped or disabled; every
      public header has its `tests/<module>/test_<header>.cpp`.
- [ ] Code style and conventions followed (run the checklist); `python tools/check_style.py
      --tests-mirror-headers` is clean (tabs, 120 columns, LF, `#pragma once`, no `using namespace`
      in headers, no Windows-macro enumerator names, no third-party includes in public headers,
      test naming, tests mirror headers). A change under `managed/` also passes
      `dotnet format --verify-no-changes managed/<project>/<project>.csproj` for `Conjure.Managed`,
      `Conjure.Bootstrap`, `Conjure.TestScripts` and `Conjure.Ui` (a blocking CI step).
- [ ] Public headers compile on their own (`conjure_header_check`, part of the default build) and
      are documented with `<summary>` blocks; module README updated.
- [ ] No third-party header leaks into public headers (glm excepted).
- [ ] No platform ifdefs outside the allowed files.
- [ ] Documentation: the docs lane writes and updates the C++ guides, the other Learn the Source pages and the
      Create with Conjure pages. The report and the commit body list DOCS OWED (each page and the change it
      needs). The change makes only the docs edits that `docs.check`, `docs.generated_up_to_date` and the strict
      site build need: a new module's handbook stub (`python tools/docs.py new module ...`) and its `mkdocs.yml`
      entry in the Engine section of Learn the Source, and the output of `python tools/docs.py regenerate` after
      a public header changed (generated text only, never authored prose), and the output of
      `python tools/docs.py csharp` and then `regenerate` after the C# SDK's public API or its `///` comments
      changed (a new public type or member needs its `/// <summary>`, written for game makers). A new public header
      needs nothing in Create with Conjure. `python tools/docs.py check` passes.
- [ ] `python tools/generate_agent_skills.py --check` passes (CTest `agents.skills_up_to_date`) after a change to
      `AGENTS.md`, a skill under `.claude/skills/`, or anything they cite. Besides the generated editor skill, it
      holds `AGENTS.md` and the code-lane skills to the tree: every cited path, design-note, `ARCHITECTURE.md` or
      `CONVENTIONS.md` section, D row, preset and CI job must exist, and every skill must be listed in section 1. So
      renumbering a section, removing a D row, moving a file or renaming a preset or job fails it.
- [ ] Report lists what was built, what was tested, and anything left undone.

## 7. Pushing and check rounds

- **Reviewed and tested work is pushed without asking.** Once a change is reviewed (a review by the managing session
  counts) and tested, it goes to `main` as a fast-forward push; no session asks the maintainer for a push OK. If a
  session's own permission settings refuse the push, it reports that and stops: it never routes the push through
  another session.
- **Checks match the change.** Run the checks a change needs and no more: a small change never sets off a full test,
  verification and fix round.
- **The editor is used, not only tested.** Each wave's check round includes a real-mouse interactive test of what
  that wave changed in the editor: the changed buttons, panels and tools used, scene objects moved, the rendering
  watched, with pictures sampled for an agent to view and memory and frame times logged. It runs as long as the
  changes need; there is no fixed length. At the end of a full wave (for the UI system, after U0 through its last
  U-wave, before the demo games) a full code sweep runs, then the long-session clock test (unit tests that start the
  engine's clock about 30 hours in and check the code that time drives), then an 8-hour real-mouse stress test, run
  overnight, covers everything else and tries to break the editor; it is judged on growth over the run (memory
  against the entity count, handles, frame times), not on end values. The driver, `tools/editor_soak.py`, is tooling
  outside the engine (rule 12); `docs/design/08_testing.md` 7.5 has its command lines. These runs take over the
  maintainer's desktop, so each one starts only when `python -I tools/desktop_idle.py` exits 0 (both self-hosted
  runners idle, five minutes with no input) and stops at once on the maintainer's input; the 8-hour run also starts
  only in a night window.
