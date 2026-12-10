---
name: add-engine-module
description: Create a new Conjure engine module (static library + tests) with the correct layout, CMake registration, logging category, README and the documentation stubs the docs checks need. Use when adding a subsystem such as a new backend, importer family or gameplay system.
---

# Add an engine module

A module is a static library `conjure_<name>` (alias `conjure::<name>`) living in
`engine/src/<name>/` with public headers in `engine/include/conjure/<name>/` and tests in
`tests/<name>/`.

## Steps

1. **Register the name** in `engine/CMakeLists.txt` (`CONJURE_ENGINE_MODULES`, in dependency
   order) and `tests/CMakeLists.txt` (`CONJURE_TEST_MODULES`). Every listed name needs its directory
   with a `CMakeLists.txt`, or the configure stops.

2. **Create the layout**

   ```
   engine/include/conjure/<name>/<type>.h          public headers, one class each
   engine/include/conjure/<name>/log_category.h    CONJURE_DECLARE_ENGINE_LOG_CATEGORY(LOG_<NAME>);
   engine/src/<name>/CMakeLists.txt
   engine/src/<name>/log_category.cpp              CONJURE_DEFINE_LOG_CATEGORY(LOG_<NAME>, "<name>");
   engine/src/<name>/<type>.cpp
   engine/src/<name>/README.md
   tests/<name>/CMakeLists.txt
   tests/<name>/test_<type>.cpp
   tests/<name>/test_log_category.cpp              LOG_<NAME> is registered as "<name>" and reaches the sinks
   docs/handbook/engine/<name>.md                  handbook stub (step 8)
   docs/api/<name>/index.md                        names every public header (step 8)
   ```

   `log_category.h` declares the category inside `namespace conjure::<name>`; `log_category.cpp` includes
   `"conjure/<name>/log_category.h"` and defines it in the same namespace. The header is public and exported:
   `CONJURE_DECLARE_ENGINE_LOG_CATEGORY` declares the category `extern CONJURE_API` (`conjure/core/log.h`),
   so plugins and executables that link `conjure_shared` can log under it. Model the three files on
   `engine/include/conjure/ecs/log_category.h`, `engine/src/ecs/log_category.cpp` and
   `tests/ecs/test_log_category.cpp`.

3. **CMake** - `engine/src/<name>/CMakeLists.txt`:

   ```cmake
   if(NOT CONJURE_WITH_<FEATURE>)      # only for optional subsystems
       return()
   endif()

   conjure_add_module(<name>
       PUBLIC_HEADERS
           ${PROJECT_SOURCE_DIR}/engine/include/conjure/<name>/log_category.h
           ${PROJECT_SOURCE_DIR}/engine/include/conjure/<name>/<type>.h
       SOURCES
           log_category.cpp
           <type>.cpp
       PUBLIC_DEPS
           conjure::core
       PRIVATE_DEPS
           conjure::thirdparty::<lib>      # third-party stays private
   )
   ```

   `tests/<name>/CMakeLists.txt`:

   ```cmake
   if(NOT TARGET conjure::<name>)
       return()
   endif()

   conjure_add_test_module(<name>
       SOURCES
           test_log_category.cpp
           test_<type>.cpp
       LABELS <extra labels, optional>
       TIMEOUT 120
   )
   conjure_header_check(conjure_<name>)
   ```

   One `test_<type>.cpp` per public header, `log_category.h` included (`tools/check_style.py
   --tests-mirror-headers` enforces it); every `TEST_CASE` becomes its own CTest entry `<name>.<case>`.

   `conjure_add_module` compiles the library with `CONJURE_SHARED_EXPORTS` and hidden visibility and registers it
   for the umbrella shared library (`conjure_register_static_library` in `cmake/ConjureModule.cmake`), which
   `conjure_shared` whole-archives. Plugins, `conjure_editor` and `conjure_runtime` link only `conjure_shared`, so
   anything they call that is defined out of line must carry `CONJURE_API` (step 5).

4. **Backends.** If the module talks to hardware or an OS service, define an abstract backend
   interface in `engine/src/<name>/backend/<name>_backend.h`, implement the real one
   (`glfw_backend.cpp`, `miniaudio_backend.cpp`, ...) and a `null_backend.cpp` that behaves
   deterministically with no external resources. Tests use the null backend.

5. **Public API rules.** No third-party includes in public headers (glm excepted). Failures return
   `core::result<T>`. Handles over pointers. `<summary>` documentation on public methods. Every
   non-template public class that declares a member out of line, every namespace-scope function that is not
   a template, inline, constexpr, consteval or friend, and every `extern` variable carries `CONJURE_API`
   (`conjure/core/api.h`); `tools/check_exports.py` (CTest `exports.check_annotations` and the
   `style-and-headers` CI job) rejects one without it. Header-only code needs no annotation. Code that a
   Distribution build ships follows `docs/CONVENTIONS.md` section 9 (console portability): run-time code loading
   only from its allowlist, file IO through `core::vfs`, an explicit memory budget, and the operating system and
   graphics API reached only through `platform`, `core` and `rhi`.

6. **Tests first or alongside.** Every public type: construction/destruction, happy path,
   failure path, edge cases, and any threading guarantees. Each file opens with
   `#include "conjure/testing/doctest.h"` and `TEST_SUITE("<name>/<type>")`; cases are named
   `TEST_CASE("<type> - <behaviour>")`. Use the `conjure::testing` helpers from
   `conjure/testing/*.h`: `log_capture`, `expect_assert` / `CONJURE_CHECK_ASSERTS`,
   `memory_guard`, `allocation_scope` / `CONJURE_CHECK_NO_ALLOCATIONS`, `temp_directory`,
   `CONJURE_REQUIRE_OK` / `CONJURE_CHECK_ERROR`, `CONJURE_REQUIRE_NOT_NULL` (a pointer the case goes
   on to use), `CONJURE_CHECK_APPROX` (see `docs/CONVENTIONS.md` section 6).

   A module whose systems run in the frame also gets an engine subsystem in
   `engine/src/engine/subsystems/<name>_subsystem.{h,cpp}` (an `engine_subsystem`,
   `conjure/engine/engine_subsystem.h`; model it on `physics_subsystem`) and at least one `tests/integration` case
   that runs it through the engine. A built-in subsystem runs only once `application::start_subsystems`
   (`engine/src/engine/application.cpp`) pushes it: add it there at its place in the startup order of
   `docs/design/06_engine_loop.md` 3.4, under the module's `CONJURE_WITH_*` guard, and list its sources in
   `engine/src/engine/CMakeLists.txt` under the same option, as physics does. Every system it adds keeps
   `tests/integration/test_determinism.cpp` green; that file compares runs at 0, 2 and 8 job workers.

7. **README.md** in `engine/src/<name>/`: purpose, main types, threading model, dependencies,
   how to test.

8. **Documentation: the docs lane writes the pages.** The docs lane writes and updates the wiki and handbook
   pages. The change makes only the docs edits that `docs.check`, `docs.generated_up_to_date` and the strict site
   build need: a new public header named by include path in `docs/api/<module>/`, a new module's handbook stub, the
   `mkdocs.yml` navigation entries of a new module's handbook stub and wiki pages, and the output of
   `python tools/docs.py regenerate` after a public header changed (generated text only, never authored prose).
   For a new module, in this order:
   - the handbook stub, `python tools/docs.py new module docs/handbook/engine/<name>.md --module <name> --title
     "<Title>"` (`tools/check_docs.py` fails on an engine module without `docs/handbook/engine/<name>.md`);
   - every public header named by include path, `conjure/<name>/<header>.h`, in a page under `docs/api/<name>/`
     (`log_category.h` included; `tools/check_docs.py` fails on a header no wiki page names), for a new folder
     `python tools/docs.py new wiki docs/api/<name>/index.md --module <name> --header <header>.h`;
   - the navigation entries of the new pages in `mkdocs.yml` (entries only): `handbook/engine/<name>.md` in the
     Engine section of the Learn the Source tab, and `api/<name>/index.md` (with any other new `docs/api/<name>/`
     page) in the Create with Conjure tab. `regenerate` refuses a module whose overview is not listed
     (`tools/docs_engineering.py`, `navigation`), and `python tools/docs.py build` (`mkdocs build --strict`) fails
     on a page left out of the navigation (`tools/docs_site.py` warns on omitted files);
   - `python tools/docs.py regenerate`, which writes the generated header pages, the module's row in the engine
     scope page `docs/handbook/engine.md` and the header and type navigation under each module listed in
     `mkdocs.yml` (generated text only, never authored prose).

   Then list as DOCS OWED, in the report and the commit body, every page the docs lane owes: the content of the
   handbook stub and the `docs/api/<name>/` pages, the module's entry in `docs/api/index.md`, and any other page
   the module makes untrue or incomplete.

9. Build and test (`python tools/build.py --test -R <name>`), run `python tools/docs.py check` and
   `python tools/docs.py build` (the strict site build, without `-q`), run the review checklist, commit as
   `<name>: add module skeleton` (or a more specific subject).

## Design references

- `docs/ARCHITECTURE.md` section 10 (where to find what), section 2 (module map, dependency graph, ownership) and
  section 4 (module contracts)
- `docs/design/07_modules.md` (module system; section 5 for `conjure_shared` and `CONJURE_API`)
- `docs/design/06_engine_loop.md` 2.9 (subsystems)
- `docs/design/08_testing.md` 5.2 (required coverage per module) and 7.4 (definition of done for a module)
- `docs/design/09_cross_area_resolutions.md` (cross-area resolutions)
