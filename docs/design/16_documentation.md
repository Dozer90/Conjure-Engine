# 16 - Documentation system

Status: **binding**. The page shapes and author workflow are specified by
`.claude/skills/write-docs/SKILL.md`. This record describes the tooling supporting those requirements.

## 1. Overview and decisions

| Id | Decision |
|---|---|
| D1 | Two Markdown sets with two audiences. **Create with Conjure** (`docs/api/`) is for people making games with Conjure: the editor, its settings and customisation, C# scripting, how-tos, tutorials and the C# API reference, with screenshots. It holds no C++ and nothing about how the engine is built inside. **Learn the Source** (`docs/handbook/`) is for people working on the engine: how it works, why it works that way, and how to change it; it is the only home for C++, the modules' C++ guides included (D5). A Create page may link into Learn the Source (to build from source, say), never into design notes, engine source or the agent guide. Amended 2026-12-11: until then Create was the engine's public C++ API wiki, and its 66 topic pages moved to the C++ guides. |
| D2 | One searchable MkDocs Material site, with one navigation tab per set and a landing page. Output uses flat `.html` paths so `docs/handbook/engine/core/guides/containers.md` becomes `site/handbook/engine/core/guides/containers.html`. |
| D3 | Callouts use GitHub alerts: NOTE for context, TIP for a better practice, IMPORTANT for required actions, WARNING for gotchas, and CAUTION for undefined behaviour or data loss. Tools validate the syntax and five kinds; review validates the meaning. |
| D4 | Pages use the title, breadcrumbs, metadata, and sections in the skill's five templates. Badges, numbered headings, explicit contents lists, and a fixed page-length limit are not mandatory. Existing pages can retain helpful navigation elements. |
| D5 | Every `.h` under `engine/include/conjure/<module>/` has a generated header page in Learn the Source (D6). A module's **C++ guides**, `docs/handbook/<scope>/<module>/guides/<topic>.md` with an optional `index.md`, teach its public C++ API by topic and name the headers they cover by include path in an inline code span; one guide can cover several headers, and each named header's page links back to it. Amended 2026-12-11: until then every header had to be named in a page under `docs/api/<module>/`, which kept C++ in the game makers' set (D1). |
| D6 | The handbook has Engine and Editor scope pages, module pages under `<scope>/<module>.md`, header indexes under `<scope>/<module>/<header>.md`, complete structure/class pages beneath each header, and each module's C++ guides under `<scope>/<module>/guides/` (D5; amended 2026-12-11). The editor libraries belong to the Editor scope even though their source lives in `engine/src/editor/`. |
| D7 | Code is the source of truth. Quote short signatures by hand and update documentation with the code it describes; never paste a whole header. Amended 2026-12-08: the docs lane writes the pages a change owes, and the change lists them as DOCS OWED (section 5). |
| D8 | Examples are complete, under 30 lines, follow the code style, and are drawn from real tests. Review checks compilation and semantic completeness; the Markdown tools do not compile snippets. C++ examples appear only in Learn the Source; Create's examples are C# and editor steps (amended 2026-12-11). |
| D9 | `tools/check_docs.py` checks local links and anchors, the boundaries between the sets, alert syntax, unfinished markers, the Create rule (a Create page holds no C++ code block, `conjure::` or other C++ scope name, `#include`, C++ header or source file name, or engine source path) and scoped module-page coverage. It has no badge or page-length requirement. Amended 2026-12-11: the check that every header be named in `docs/api/` went with D5; it also scans every `///` comment of the shipped C# SDK against the publication policy and for the work around the code (ticket numbers, commit hashes, work-lane labels, "the owner", `build/` paths), fails a published comment that names the engine's layout (a "Mirror of" note, a byte size in parentheses, a dotted engine name outside quotes), and fails a type or member of the C# API reference without a summary that the shrinking undocumented list does not name (section 4). |
| D10 | Documentation is reviewed with its owning code (since 2026-12-08, in the docs lane's own changes: section 5). Create speaks to game makers in the terms of the editor and C#; a C++ guide introduces the simple facade before lower-level details; the rest of the handbook explains internals precisely (amended 2026-12-11). British spelling and the skill's review rules apply. |
| D11 | **Create pages show the real editor** (decided 2026-12-11, 2026-12-15 and 2026-12-16). Pictures are Windows' own capture of the normal editor window, never an engine render: no engine code exists for documentation (AGENTS.md rule 12), so `tools/docs_screenshots.py` drives the editor through its protocol and the real pointer. Every picture is one editor state, a 1920x1080 window at 100 % UI scale in the Midnight theme with a fresh user configuration, and the status bar is shown as it is. A page marks each picture with a `screenshot` marker and keeps a command file that takes it; scene-dependent values live in the file's `vars`, because the first pictures, taken in a sample project, are drafts for measuring, and the published ones come from a real scene once the engine is ready. Pictures are lossless JPEG XL, the engine's image standard, and the site serves each with a PNG copy. A run moves the maintainer's real pointer, so it starts only when `python -I tools/desktop_idle.py` exits 0 (both self-hosted runners idle and five minutes with no input), and the maintainer reviews every new or changed picture before it is committed. | Pictures of the editor the reader will use are worth more than mockups, and taking them from outside the engine keeps documentation code out of the product. One fixed state makes a picture comparable from run to run, so an unchanged picture is never rewritten. |

## 2. Layout

```text
mkdocs.yml                               site configuration and navigation
 docs/api/<page>.md                       Create with Conjure: pages for game makers
 docs/api/csharp/                         the generated C# API reference, Create's last section
 docs/generated/csharp_api.json           the C# API model the reference is rendered from
 docs/handbook/<chapter>.md               contributor chapters
 docs/handbook/engine.md                  Engine scope
 docs/handbook/editor.md                  Editor scope
 docs/handbook/<scope>/<module>.md        module overview
 docs/handbook/<scope>/<module>/<name>.md detailed header/area page
 docs/handbook/<scope>/<module>/guides/   the module's C++ guides (D5)
 docs/design/                            design record, linked from the handbook
 docs/assets/                            styles, images, and diagrams
 tools/docs_templates/                   five reusable page templates
 tools/create_doc.py                      safe draft creation
 tools/regenerate_docs.py                 content-preserving regeneration and public-header detail pages
 tools/check_docs.py                      dependency-free validation
 tools/docs_site.py                       site rendering and page validation
 tools/csharp_api/                        .NET tool reading the built C# SDK into the model
 tools/csharp_api_model.py                builds the SDK and the tool; writes or checks the model
 tools/docs_csharp.py                     renders the reference; scans the SDK's /// comments
 tools/docs_requirements.txt              pinned documentation dependencies
```

`docs/assets/` holds two kinds of file. Conjure's own are `brand/` (the logo masters and per-size icon drawings),
`diagrams/` (the module dependency graphs), `editor_mockup/` (the six renders of the approved editor mockup, saved on
2026-11-17, one per original built-in theme, as lossless JPEG XL: the editor's starting design, kept as history;
since editor UX round 2, #249, 2026-12-09, the approved editor's own renders are the reference and no tool reads
them), `README.txt`, the version stamp `material-version.txt`, and Conjure's own `stylesheets/conjure-docs.css`,
`javascripts/conjure-docs.js` and `javascripts/handbook-redirects.js`.
Every other file is vendored: it is registered with its notice in `third_party/CMakeLists.txt` and its licence text
lies under `docs/assets/licenses/`. `tools/tests/test_docs_site.py` holds the folder to that split. The README of an
asset folder (`editor_mockup/README.md`) describes its files to people browsing the repository and is excluded from
the site (`exclude_docs` in `mkdocs.yml`); the images themselves are published.

Source and include paths in metadata name actual repository files. The handbook scope is an audience grouping,
so it does not imply an extra `conjure/` component in implementation paths. Engine implementations live under
`engine/src/<module>/`. Tests may be nested below `tests/<module>/`.

## 3. Page templates

| Page type | Reusable template | Shape |
|---|---|---|
| Create page | None yet: a chapter with purpose and body regions | Trail from the Create home page (above the title), title, purpose, body. Each picture is a `screenshot` marker with the picture's link below it (D11, section 4). |
| C# API reference | None: `tools/docs_csharp.py` renders every page | Home page: purpose and a namespace table. Namespace page: purpose and one table per kind of type. Type page: trail (Create home, the reference, the namespace, enclosing types) above the title, metadata (Type, Namespace, Assembly, Declared in, Inheritance, Implements), summary, Syntax, remarks, notes, Nested Types, then Members (an enumeration) or Constructors, Fields, Properties, Events, Methods and Operators, and Derived Types or Implemented By. Authored text lives only in the `purpose` and `notes` regions. |
| C++ guide | `tools/docs_templates/guide.md` | Trail (scope, module, the module's guide index) above the title, title, metadata (Name, Module, `#include`, Overview), purpose, Syntax, At a glance, Variables and Properties, Functions, See also. A module's `guides/index.md` is a chapter. |
| Handbook scope | `tools/docs_templates/handbook-scope.md` | Title, purpose, module table. |
| Handbook module | `tools/docs_templates/handbook-module.md` | Scope breadcrumb (above the title), title, metadata, purpose/position, header table; applicable internals, threading, extension points, and tests follow. |
| Handbook header | `tools/docs_templates/handbook-header.md` | Breadcrumbs, file/API metadata, purpose, and separate Structs and Classes indexes. |
| Handbook type | `tools/docs_templates/handbook-type.md` | Type/source/API metadata, Syntax, applicable inheritance, Constructors, Destructors, Variables, Functions, and supported Operator Overloads. |

The site supports metadata tables beginning with a separator row, without a visible column-heading row. Inside
table code spans, embedded Markdown links render as clickable code signatures. Ordinary inline code and fenced
examples remain literal. These two rendering extensions belong to the site; GitHub's native Markdown rendering
can display the embedded syntax literally. Standard Markdown tables and links remain supported in both places.

## 4. Tooling

`python tools/docs.py install` creates `.venv-docs/` and installs the pinned requirements. `check` runs with the
calling interpreter in isolated mode and uses only the standard library. `build` runs `mkdocs build --strict`
inside the documentation environment; `serve` runs the live preview. All subprocesses run at the repository root.

`python tools/docs.py new --help` describes draft creation. Drafts use the five reusable templates, calculate
relative breadcrumbs and sibling links, require real public headers for header and guide drafts, and never overwrite
existing files. Authors supply the content and register navigation/index entries; the tool does not invent API
behaviour or claim a generated draft is finished documentation.

`python tools/docs.py regenerate` applies the five templates to existing API/handbook content and creates one detail
page per public header. It preserves authored prose/examples, refreshes source-derived metadata and summaries, and
registers header detail and C++ guide navigation (a module's guides, its index first, under its overview). `--check`
detects drift without writing. Authored additions belong in the marked `doc-content` regions; generated metadata and
summaries are recomputed from source. The regeneration command does not modify design records or skill files.

`python tools/docs.py csharp` builds the C# SDK and the model tool (`tools/csharp_api`, a .NET project without
package references) and writes `docs/generated/csharp_api.json`: the public types of `Conjure`,
`Conjure.Components` and `Conjure.Dod`, the exceptions the SDK throws at scripts, and every public type their
declarations use, each with its declaration and `///` comment, read by reflection without running the SDK's code.
`regenerate` renders the model into the C# API reference under `docs/api/csharp/` and its navigation group, last in
the Create with Conjure tab. Declarations link the reference's own pages, and base-library types their Microsoft
Learn pages; prose links the names the model knows. CTest `docs.csharp_model_up_to_date`, registered with the
managed build, fails when the model differs from the SDK the tree built; `docs.generated_up_to_date` fails when the
pages differ from the model. `docs/generated/csharp_api_undocumented.txt` lists the types and members without a
summary: `regenerate` drops each entry that gained one, nothing adds to it, and `check` fails a missing summary the
list does not name.

Internal links must be relative. The checker resolves URL-escaped paths and query/fragment components,
requires targets to exist, verifies Markdown heading anchors, and rejects forbidden wiki destinations. HTTP(S)
and mail links are external references and are not crawled. Directory breadcrumbs require an `index.md` target;
the site turns them into explicit page links before rendering. Missing anchors and unrecognised internal site
links fail strict builds. Design records remain outside navigation and are listed informationally.

**Screenshots** (D11). `tools/docs_screenshots.py` takes the Create pages' pictures. A marker
`<!-- screenshot: <page>/<id>: <what it shows>; <editor state> -->` stands where each picture goes, and
`docs/api/images/<page>/commands.json` takes it: an optional project to copy into the run root, `vars`, and the
requests, which are protocol requests, shots (an optional crop, highlighted controls, and ignored rectangles in window
pixels, frames to wait, the pointer shown or not) and input (click, move, drag, text, key). The tool starts the editor
in a window, replays the file over `--ai-stdio`, moves the real pointer for input, and captures the window with
Windows' own capture (`tools/docs_window.py`). A highlight, drawn on the captured picture, is an orange box around a
control, with the step's number when the page gives one and the rest of the picture darkened. A run stops at its next
step when anyone else uses the mouse or keyboard or another window takes the front, and it refuses a run root, an
editor folder or a log that would put the user's name in a picture. A picture is written as lossless JPEG XL with
libjxl's `cjxl` beside the command file, only when it differs from the committed one beyond a small tolerance.
`--markers` checks markers against command files without an editor, on any OS. The page shows the picture as
`![...](images/<page>/<id>.jxl)` below its marker.

`tools/docs_pictures.py`, a MkDocs hook registered after `tools/docs_site.py`, rewrites each `.jxl` image into a
`<picture>` with a PNG copy that `djxl` decodes, and leaves the command files out of the site. libjxl's tools are
built once outside the engine and found through `CONJURE_JXL_TOOLS`. A build whose pages show `.jxl` pictures fails
without `djxl`; a build for the live site sets `CONJURE_DOCS_DEPLOY=1` and stops when `djxl` is missing or a
conversion fails; CI's documentation job, which has no `djxl` and publishes nothing, builds with
`CONJURE_DOCS_CHECK_ONLY=1` and keeps the plain pictures.

GitHub alerts render with the configured admonitions plugin. Mermaid fences render as diagrams through the
Material/SuperFences integration. Images and ordinary blockquotes use standard Markdown.

## 5. Integration with the development process

The docs lane writes and updates the Create and handbook pages; a code change does not write their prose. The
change's report and commit body list DOCS OWED: each page and the change it needs. The change makes only the
documentation edits that `docs.check`, `docs.generated_up_to_date` and the strict site build
(`python tools/docs.py build`) need:

- a new module's handbook stub, `docs/handbook/engine/<module>.md` (`python tools/docs.py new module`);
- the `mkdocs.yml` navigation entry of that stub, `handbook/engine/<module>.md`, in the Engine section of the Learn the
  Source tab (`regenerate` lists the module's header pages and C++ guides beneath it). `regenerate` refuses a
  module whose overview is not listed (`tools/docs_engineering.py`, `navigation`), and the strict build fails on a
  page left out of the navigation (`tools/docs_site.py` warns on omitted files);
- the output of `python tools/docs.py regenerate` after a public header changed (generated text only, never
  authored prose);
- the output of `python tools/docs.py csharp` and then `regenerate` after the C# SDK's public API or its `///`
  comments changed. A new public type or member needs its `/// <summary>`, written for game makers: it lands on a
  Create page.

`python tools/docs.py check` passes. The docs lane then writes what is owed: the C++ guide covering a changed public
header, the scoped handbook module/header pages of an implementation change, the Create pages a change to what game
makers see owes (the editor, C#), and a new module's C++ guides and handbook overview content (`regenerate` writes
its row in `docs/handbook/engine.md`). Documentation remains part of the definition of done in
`AGENTS.md` section 6 (the same rule) and `08_testing.md` section 7.4 item 7.

Run `python tools/docs.py check`, then `python tools/docs.py build`, and read the generated page or live preview.
Report actual command results and any outstanding findings; another owner's finding still makes the check fail.

## 6. Tests

`tools/tests/test_check_docs.py` exercises validation with temporary repositories, including removed badge/length
requirements, the Create rule, scoped pages, local links and anchors, code examples, and alerts.
`tools/tests/test_docs.py` covers all four draft types, safe paths, no overwrite, command dispatch, and failures.
Both suites use only the standard library and run under CTest with label `docs`.

`tools/tests/test_regenerate_docs.py` checks content preservation, adoption of handwritten header pages,
repeatability, source updates, safe planning, and read-only drift detection. CTest entries `docs.regeneration_tool`
and `docs.generated_up_to_date` run the suite and freshness check. CI also checks generation before building.

`tools/tests/test_docs_site.py` runs with the installed documentation toolchain. It tests metadata tables,
clickable code signatures, all alert kinds, Mermaid, flat output paths, link rewriting, and a real strict build. It
also checks that every file under `docs/assets/` is Conjure's own (`brand/`, `diagrams/`, `editor_mockup/` and the
named files of section 2) or a vendored file whose notice and licence are registered.
The documentation CI step runs these rendering tests after installing requirements, then builds the full site.

`tools/tests/test_docs_screenshots.py`, `tools/tests/test_docs_window.py` and `tools/tests/test_docs_pictures.py`
test the screenshot tool, the window capture and input layer, and the picture hook with the standard library alone:
markers and command files, variables, the run root's rules, the input guard, the PPM, PAM and PNG files, and the
`<picture>` rewrite. Stand-ins replace the editor, Windows' capture, `user32`, `kernel32` and `djxl`, so no test
starts the editor or moves the pointer. The documentation CI step runs all three. `tools/docs_window.py` also serves
the editor's soak driver, `tools/editor_soak.py` (`08_testing.md` 7.5), which uses its key chords, wheel turns,
editor dialog check and process metrics. After a change to it, run the driver's tests too,
`tools/tests/test_editor_soak.py`, which CI runs in its tool self-tests.
