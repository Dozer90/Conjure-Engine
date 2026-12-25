---
name: code-review-checklist
description: The mandatory pre-commit review for Conjure. Use before every commit, when reviewing another agent's work, or when asked to check code quality or style compliance.
---

# Code review checklist

Review the full diff (`git diff` / `git diff --cached`), not just the files you remember
touching. Every item must hold. Fix, do not waive.

## Correctness

- [ ] Builds with warnings as errors in Debug on the host (`python tools/build.py --test`).
- [ ] All tests pass. New behaviour has tests: happy path, failure path, edge cases.
- [ ] Test integrity (owner's rule): "Never change a test's conditions, workload or environment to make it pass;
      fixing broken setup or a harness bug is allowed when the change says so plainly."
- [ ] No test is skipped or disabled. A case that cannot run exits 77 through a precondition and CI's
      `tools/ctest_check_skips.py` fails the leg unless a label or name tag allowed there stands for the precondition
      the case printed; a disabled test always fails it.
- [ ] A test also runs in Distribution (the nightly's unit suite; no pull-request leg builds it), where
      `CONJURE_ASSERT` and `CONJURE_VERIFY`'s assert, TRACE/DEBUG logging, the bindings call counters and their
      per-frame failure-log bit are compiled out (`CONJURE_FATAL_ASSERT` stays). Under `tests/`, a count of those
      asserts compares with `testing::expected_asserts(n)`, a check of their message or of the handler sits under
      `#if CONJURE_ASSERTS_ENABLED`, a new case that checks what an asserting call returns makes the call in an
      `expect_assert` scope rather than inside `CONJURE_CHECK_ASSERTS` (whose statement Distribution never runs), and
      a TRACE/DEBUG expectation, a `call_count` check or a `failure_logged_this_frame` check sits under
      `#if !CONJURE_DISTRIBUTION`.
- [ ] The change is read as GCC and Clang compile it, which a Windows host does not do: `cmake/ConjureWarnings.cmake`
      gives them `-Wall -Wextra -Wpedantic -Wshadow -Wnon-virtual-dtor -Wold-style-cast -Wcast-align -Wunused
      -Woverloaded-virtual -Wconversion -Wsign-conversion -Wnull-dereference -Wdouble-promotion -Wformat=2
      -Wimplicit-fallthrough`, on GCC also `-Wmisleading-indentation -Wduplicated-cond -Wduplicated-branches
      -Wlogical-op`, all errors under `-Werror`, and MSVC's `/W4` does not report all of them. POSIX and macOS
      sources, which the host never compiles, include every header they use and match the shared header's
      signatures.
- [ ] No undefined behaviour: no uninitialised reads, no signed overflow, no dangling
      references/`string_view`s/`span`s, no use-after-move, no data races.
- [ ] Every `result<T>` is checked before `value()`. Every `CONJURE_TRY` return type matches.
- [ ] Resource ownership is explicit (`unique_ptr`, handles, RAII). No raw `new`/`delete`.
- [ ] Threading: shared state documented and guarded; nothing blocks the main thread per frame
      that could be a job.
- [ ] Error paths log at the right level and leave objects in a valid state.

## Style (docs/CODE_STYLE.cpp)

- [ ] 4 spaces, no tabs, lines <= 120 (aim for 100).
- [ ] snake_case namespaces/types/functions; camelCase locals and parameters; `m` prefix members,
      `s` prefix statics; ALL_CAPS constants, enumerators and macros; PascalCase template params.
- [ ] Braces on every control statement; early-out instead of nesting.
- [ ] One declaration per line; every variable initialised at declaration.
- [ ] `*` and `&` hug the name (`int *ptr`, `const foo &ref`).
- [ ] Wrapped argument lists: all arguments moved to new lines with two-space indent, closing
      parenthesis on its own line followed by `{`.
- [ ] Class layout: access modifier first; variables, then constructors/destructors, then
      methods, each section starting with its own access modifier; ctor/dtor defined in the .cpp
      even when empty; initialiser lists with the colon on the first line then follow the same rules
      as set for `Wrapped argument lists` above.
- [ ] `enum class` with explicit underlying type for every enumeration, flag sets included
      (`docs/CONVENTIONS.md` section 3 refines the style guide here): flag enumerations end in `_flags`, have a
      `NONE = 0` member and get their operators from `CONJURE_ENUM_FLAGS(type);`.
- [ ] Public methods have `/// <summary>` blocks; comments explain *why*; proper grammar.
- [ ] Heading comment blocks separate sections in long files.
- [ ] C#: a change under `managed/` passes `dotnet format --verify-no-changes
      managed/<project>/<project>.csproj` for `Conjure.Managed`, `Conjure.Bootstrap`, `Conjure.TestScripts` and
      `Conjure.Ui` (rules in the `[*.cs]` section of `.editorconfig`; a blocking CI step).

## Conventions (docs/CONVENTIONS.md)

- [ ] Absolutely no code goes into the engine that is not for game creation (`AGENTS.md` rule 12): nothing new in
      `engine/` (the runtime, the editor, its commands and settings), and no C++ tool linking its libraries,
      exists only for docs, screenshots or other tooling. Docs, screenshot and other tooling lives outside the
      engine sources and links nothing from them. Editor output that helps the person making the game (asset
      previews, thumbnails, the UI previews) and null backends for headless runs count as game creation.
- [ ] `#pragma once`; include order own -> conjure -> third-party -> std.
- [ ] No third-party headers in `engine/include/` (glm via `conjure/core/math.h` excepted).
- [ ] No `#ifdef _WIN32` etc. outside `platform_detect.h` and backend files.
- [ ] No enumerator named after a Windows macro (`ERROR`, `DELETE`, `IN`, `OUT`, `TRUE`, ...).
- [ ] No exceptions thrown or caught in engine code.
- [ ] Log categories per module; no `printf`/`std::cout` outside the console sink and tools.
- [ ] Unity-clean: a new file-local name (anonymous namespace, `static`, file-scope `constexpr`) repeats none in
      another source of the same library; otherwise it carries the file's name as a prefix, or the source gets
      `SKIP_UNITY_BUILD_INCLUSION` with a comment (`docs/CONVENTIONS.md` section 2).
- [ ] CMake: files listed explicitly, deps through `conjure::` / `conjure::thirdparty::` aliases.
- [ ] Every non-template public class that declares a member out of line, every namespace-scope function that is not a
      template, inline, constexpr, consteval or friend, and every `extern` variable carries `CONJURE_API`
      (`tools/check_exports.py`, CTest `exports.check_annotations`).
- [ ] Code that a Distribution build ships follows `docs/CONVENTIONS.md` section 9 (console portability): run-time
      code loading only from its allowlist, file IO through `core::vfs`, explicit memory budgets, narrow seams.
- [ ] Module README updated; if a design decision changed, the design note and `docs/ARCHITECTURE.md` sections it
      changes are listed as DOCS OWED.
- [ ] Documentation (docs lane): the docs lane writes and updates the C++ guides, the other Learn the Source pages
      and the Create with Conjure pages. The report and the commit body list DOCS OWED (each page and the change it
      needs). The change makes only the docs edits that `docs.check`, `docs.generated_up_to_date` and the strict
      site build need: a new module's handbook stub and its `mkdocs.yml` navigation entry in the Engine section of
      Learn the Source, and the output of `python tools/docs.py regenerate` after a public header changed (generated
      text only, never authored prose). A new public header needs nothing in Create with Conjure.

## Hygiene

- [ ] No leftover debug output, commented-out code, `TODO` without reference, or dead code.
- [ ] No build outputs, downloaded assets or IDE files staged (`git status`).
- [ ] Generated files are regenerated, never edited by hand: `docs/generated/editor_protocol.json` with
      `conjure_editor_tests --conjure-update-golden`, then the editor-ai-control skill's generated regions and
      `commands.md` with `python tools/generate_agent_skills.py` (CTest `agents.skills_up_to_date`), in the same
      commit as the dump, and the handbook header pages with `python tools/docs.py regenerate`.
- [ ] After editing `AGENTS.md` or a skill under `.claude/skills/`, `python -I tools/generate_agent_skills.py --check`
      passes (CTest `agents.skills_up_to_date`): the paths, sections, D rows, presets and CI jobs they cite exist.
- [ ] Commit subject `module: imperative summary`; body explains why when non-obvious.

## Cross-wave gates

From the end of `docs/ARCHITECTURE.md` section 11:

- [ ] A public header change in a lower wave is a change to that module with its own tests; higher waves never
      patch around it.
- [ ] Every new component type, binding, editor command or feature lands in the same change as its `feature_test`
      entity (a request in `samples/feature_test/commands/build_feature_test.json`, with the scene its replay
      writes committed), its script call under `samples/feature_test/assets/scripts` (or an entry with a one-line reason in
      `tests/binding_exclusions.json` for a binding no script can reach), its command fixture
      (`tests/editor/data/commands/<name>.json`) or its `Conjure.Diagnostics.Check`
      (`docs/design/08_testing.md` 7.4 item 6); `tests/downloaded/test_feature_test_scene.cpp` and
      `tests/downloaded/test_feature_test_replay.cpp` pass (`python tools/download_test_assets.py` once, then
      `ctest --test-dir <build> -L downloaded --no-tests=error`; a skipped case is not a pass).
- [ ] `tests/integration/test_determinism.cpp` stays green at 0, 2 and 8 job workers for every system added.
- [ ] A `[NativeComponent]` mirror changes in the same change as the native struct it mirrors; the layout-hash
      test is the gate.

## How to run a review as an agent

1. `git diff --cached --stat` then read every changed file in full.
2. Walk every section above, noting each violation with `file:line`.
3. Fix all violations, rebuild, rerun tests.
4. Only then commit.

## Design references

- `docs/CODE_STYLE.cpp` (authoritative style) and `docs/CONVENTIONS.md` (naming, headers, errors, tests, CMake,
  git, console portability)
- `docs/design/08_testing.md` 5.1 (doctest conventions) and 7.4 (definition of done for a module)
- `docs/design/09_cross_area_resolutions.md` (cross-area resolutions)
- `docs/ARCHITECTURE.md` section 10 (where to find what)
