[Learn the Source](../index.md) → [Contributing](index.md)

# Writing Documentation
<!-- doc-template:chapter -->

<!-- doc-content:purpose:start -->
<a id="documentation"></a>

Conjure publishes Create with Conjure for people making games with Conjure and Learn the Source for contributors.
This chapter explains how to create pages, update their content, and verify the generated site.
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
<a id="1-the-two-sets"></a>

## The two sets

| Set | Reader | Organisation |
|---|---|---|
| [Create with Conjure](../../api/index.md) | People making games with Conjure. | Pages under `api/` about the editor, its layout, settings and customisation, C# scripting, how-tos and tutorials, with screenshots; the generated [C# API reference](../../api/csharp/index.md) is its last section. No C++ and no engine internals. |
| [Learn the Source](../index.md) | People changing engine source. | Contributor chapters, [Engine](../engine.md) and [Editor](../editor.md) scopes, module overviews, each module's C++ guides, header indexes, and structure/class details. The only home for C++. |

Create with Conjure speaks in the terms of the editor and C#, and links to Learn the Source for anything about the
engine's insides, for example one line for people who want to build from source. A module's C++ guides teach its
public C++ API by topic in `handbook/<scope>/<module>/guides/`; one guide may cover several headers. The pages
under `api/<module>/` are redirect pages to those guides, so older links still work.

<a id="2-anatomy-of-a-page"></a>

## Anatomy of a page

<a id="21-badge-and-sibling-pointer"></a>

<a id="21-page-types-and-sibling-pointers"></a>

### Page types and sibling pointers

Use the six supported page kinds from `tools/docs_templates/`:

| Kind | Output location | Contents |
|---|---|---|
| `guide` | `docs/handbook/<scope>/<module>/guides/<topic>.md` | Trail (scope, module, the module's guide index), title, metadata (Name, Module, `#include`, Overview), purpose, Syntax, At a glance, Variables and Properties, free sections, Functions, and See also. A module's `guides/index.md` is a chapter with a purpose and a body. |
| `scope` | `docs/handbook/<scope>.md` | Title, purpose, and Modules (Engine) or Components (Editor). |
| `module` | `docs/handbook/<scope>/<module>.md` | Scope breadcrumb, title, metadata, purpose and dependency position, header table, and applicable implementation sections. |
| `component` | `docs/handbook/editor/<component>.md` | Functional editor component, implementation ownership, header index, and authored implementation sections. |
| `header` | `docs/handbook/<scope>/<module>/<header>.md` | Breadcrumbs, file metadata with a C++ guides row, purpose, and Structs and Classes indexes. |
| `type` | `docs/handbook/<scope>/<module>/<header>/<type>.md` | Type/source metadata with a C++ guides row, Syntax, applicable inheritance, Constructors, Destructors, Variables, Functions, and supported Operator Overloads. |

A Create with Conjure page has no template yet. It is a chapter: a title, a purpose region, and a body region, with
the trail from the Create home page that regeneration writes.

Scopes are `engine` and `editor`. The sidebar presents Learn the Source, Engine, and Editor as sibling sections.
Contributor chapters and general workflows sit under Learn the Source. Engine contains modules; Editor contains
Applications, Commands and Undo, Protocol, User Interface, Widget Kit, and Editor Architecture. The editor libraries
(`conjure::editor_core`, `conjure::editor_kit`, and `conjure::editor_ui`) remain in `engine/src/editor/`, but their
documentation groups follow their functional ownership in `tools/docs_components.py`: the Widget Kit component holds the
`conjure/editor/kit/` headers. Existing editor header/type URLs remain stable; breadcrumbs and navigation point to
component overviews. Include and source metadata always describe real repository paths. Badges, numbered headings,
explicit contents lists, and a fixed page-line limit are optional rather than checker requirements.

Tables use automatic column sizing. Metadata labels are bold and non-italic; column headings share bold
italic styling. Variable tables separate Access, Name, Type, Default, and Description. Functions are alphabetical
within access groups, with one collapsed H4 disclosure for each name and its overloads. Supported operators
have their own section after Functions; empty operator sections and deleted operator declarations are omitted.
Deleted copy construction/assignment is described by an Important callout below Constructors.

<a id="22-link-conventions"></a>

### Link conventions

Use relative paths to Markdown source files and heading anchors. Use real page targets for breadcrumbs; when a
link names a directory, that directory must contain `index.md`. Include paths belong in inline code spans.

The checker follows inline links, images, reference definitions, and quoted HTML `href`/`src` values outside
literal code. It also follows embedded links inside table code signatures because those become links on the site.
URL-escaped filenames and query/fragment components are supported. Missing Markdown anchors fail validation.
HTTP(S) and mail links are accepted as external references and are not crawled.

<a id="23-alert-boxes"></a>

### Alert boxes

| Syntax | Meaning |
|---|---|
| `> [!NOTE]` | Background and context. |
| `> [!TIP]` | A better function or practice when this one is commonly misused. |
| `> [!IMPORTANT]` | An action required for the feature to work. |
| `> [!WARNING]` | Lifetime, threading, or frame-ordering gotchas. |
| `> [!CAUTION]` | Undefined behaviour or data loss. |

Write the marker alone on the first quoted line, with the message on following quoted lines. Separate boxes
with blank lines. The checker rejects other kinds and alternative admonition syntax; review checks meaning.

<a id="24-templates"></a>

### Templates

Create a draft with `python tools/docs.py new`; use `--help` for all options. For example:

```bash
python tools/docs.py new scope docs/handbook/engine.md --title "Engine"
python tools/docs.py new module docs/handbook/engine/core.md --module core --title "Core"
python tools/docs.py new component docs/handbook/editor/protocol.md --scope editor --component protocol
python tools/docs.py new header docs/handbook/engine/core/result.md --module core --header result.h
python tools/docs.py new type docs/handbook/engine/audio/audio-engine/audio-engine.md --module audio --header audio_engine.h --symbol audio_engine
python tools/docs.py new guide docs/handbook/engine/core/guides/result.md --module core --header result.h
```

Choose an unused output path; these examples fail safely when the destination already exists. Add `--scope editor`
for Editor pages; a guide takes its scope from its module and sits directly in that module's `guides/` folder.
`--header` is relative to the module include directory and must identify an existing header. The command supplies
structure and relative links, not API explanations or working examples. Registration in navigation and indexes
remains an author step, except for header pages, type pages, and C++ guides: regeneration lists those beneath
their module itself.

Metadata tables can start with a separator row, without a visible header row. The site renders these without a header row.
Code signatures inside table cells can contain Markdown links; they remain code while their names are clickable.
This custom syntax is rendered by the site hook. Use conventional Markdown links/tables where identical GitHub
rendering is required. Ordinary code examples remain literal on both surfaces.

<a id="3-writing-rules"></a>

## Writing rules

- Open the real headers and their tests. Tests can be nested under `tests/<module>/`; locate the matching file.
- In a C++ guide, name every covered public header by exact include path in an inline code span: the guide's
  `#include` row and the C++ guides row of each named header's pages are built from those names.
- Quote short signatures by hand; never paste an entire header or invent a function or parameter.
- Keep C++ examples complete and under 30 lines. Follow `docs/CODE_STYLE.cpp` and patterns from actual tests.
  C++ appears only in Learn the Source; Create with Conjure uses C# scripts and editor steps.
- Use short sentences in C++ guides, explain jargon or link the [glossary](../project-reference/glossary.md), and
  introduce the simple facade first.
- Explain handbook internals precisely. Keep shared explanations on one page and link to them elsewhere.
- Use British spelling, consistent punctuation, short paragraphs, and useful illustrations.

Semantic accuracy, callout meaning, prose quality, and example compilation require review; Markdown checks do
not establish them automatically.

<a id="4-tooling"></a>

## Tooling

<a id="41-toolsdocspy"></a>

### `tools/docs.py`

| Command | Behaviour |
|---|---|
| `python tools/docs.py install` | Creates `.venv-docs/` if needed, then installs `tools/docs_requirements.txt`. |
| `python tools/docs.py check` | Runs the dependency-free checker using the current interpreter in isolated mode. |
| `python tools/docs.py build` | Runs `mkdocs build --strict` in the documentation environment and writes `site/`. |
| `python tools/docs.py serve` | Starts the MkDocs live preview, normally at `http://127.0.0.1:8000`. |
| `python tools/docs.py new --help` | Describes the four draft types and their arguments. |
| `python tools/docs.py regenerate` | Refreshes all existing Create with Conjure and Learn the Source pages and the detail page for every public header, preserving authored content. |
| `python tools/docs.py regenerate --check` | Reports generated-content drift without writing any files. |
| `python tools/docs.py csharp` | Builds the C# SDK and the model tool and rewrites `docs/generated/csharp_api.json`, the model `regenerate` renders the C# API reference from; `--check` reports drift without writing. |
| `python tools/docs.py assets` | Creates missing, readable CSS and JavaScript source assets without overwriting edits. |
| `python tools/docs.py assets --format` | Formats existing source CSS and JavaScript using four-space indentation. |

The four original commands take no additional arguments. Child exit codes are returned to the caller. Missing
toolchains and invalid command forms fail rather than silently installing packages or changing another environment.

Regeneration shares the same page layouts as draft creation. It updates metadata, module header tables, source
declaration summaries, implementation/test references, breadcrumbs, and navigation. Existing explanations and
examples are retained in `doc-content` regions; edit those regions to add handwritten detail. Generated header
summaries come from the real source comments, and shared algorithms/threading contracts link to module chapters.
Header pages index complete structures/classes and group enumerations, aliases, concepts, constants, variables,
and free functions by kind. Member details live on structure/class pages. Empty sections are omitted. Short
declarations retain access levels, static/constant qualifiers, and member signatures while omitting function
bodies. The lexical inventory includes conditional branches as written; it does not expand macros or infer
inherited members. Macro invocations remain visible as source declarations.
Legacy section anchors remain available after headings are rearranged. Run `regenerate` after changing public-header documentation or templates,
then run `check` and `build`.

The C# API reference under `docs/api/csharp/` is rendered from `docs/generated/csharp_api.json`, which
`python tools/docs.py csharp` writes from the built C# SDK: its public types, their declarations and their `///`
comments. After a change to the SDK's public API or comments, run `csharp`, then `regenerate`. Authored text on
those pages lives only in the `purpose` region of the reference's home and namespace pages and the `notes` region of
a type page; a description belongs in the member's `///` comment, which the IDE's tooltip shows too.

<a id="42-toolscheck_docspy"></a>

### `tools/check_docs.py`

The checker scans the site landing page and every Markdown page beneath `docs/api/` and `docs/handbook/`. It
checks relative local links, Markdown anchors, forbidden Create with Conjure link destinations, supported alert
kinds/syntax, and unfinished marker words. Published pages describe current behavior and technical contracts.
Internal planning provenance, authoring instructions, rollout labels, and reference identifiers are excluded.
Regeneration cleans source-comment citations, and the checker rejects remaining provenance before publication.
It holds the `///` comments of the shipped C# SDK to the same policy, and also fails a ticket number, a commit hash,
a work-lane label, "the owner" or a `build/` path in them. A published comment (one the reference shows) also
fails on the engine's layout: a "Mirror of" note, a byte size in parentheses, or a dotted engine name outside
quotes, such as `conjure.renderer.light_data` or `scene.guid`. Such notes belong in a plain `//` comment above the
`///` block. A type or member of the C# API reference without a
`/// <summary>` fails the check unless `docs/generated/csharp_api_undocumented.txt` names it; that list only
shrinks.

A Create with Conjure page, other than a redirect page, holds no C++. The checker fails it on a C++ code block,
the `conjure::` namespace or any other C++ scope name (`renderer::camera`; C#'s own `global::` is allowed), an
`#include`, a `CONJURE_` macro name, a C++ header or source file name, or an engine
source path (a top-level source folder such as `engine/` or `tools/` followed by a folder). Links into Learn the
Source are allowed. Every public header has a generated header page in Learn the Source; no check requires a
header to be named in a guide.

Engine modules need their scoped handbook overviews. The editor application retains the combined architecture
page at `handbook/editor/editor.md`; each populated editor component also needs its own overview. Header pages
and scope indexes supplement these overviews. Assign a new editor root header to a component explicitly.

The checker prints one line per finding and exits 1 when any remain; it prints `docs.check: clean` and exits 0
otherwise. Findings are not exempted by ownership; no badge or fixed page-length requirement applies.

<a id="43-test-entries-and-ci"></a>

### Test entries and CI

CTest entries `docs.check`, `docs.check_tool`, `docs.driver_tool`, `docs.regeneration_tool`, and
`docs.generated_up_to_date`, `docs.publication_policy_tool`, `docs.declaration_inventory_tool` and
`docs.csharp_reference_tool` use label `docs`. `docs.csharp_model_up_to_date`, registered with the managed build,
needs the .NET SDK: it builds the model tool and compares the model it writes from the tree's C# SDK with the
committed one.
The tool suites and generated-content check run
with only the standard library. Rendering tests in `tools/tests/test_docs_site.py` run using the documentation
environment after its dependencies are installed, both locally and in the documentation CI step.

### Screenshots of the editor

The pictures on Create with Conjure pages are captures of the real editor window, taken by
`tools/docs_screenshots.py`; its docstring documents the markers, the command files and how to run it. A page marks
each picture with `<!-- screenshot: <page>/<id>: <what it shows>; <editor state> -->`, keeps the command file that
takes it in `docs/api/images/<page>/commands.json`, and shows the lossless JPEG XL picture below the marker as
`![...](images/<page>/<id>.jxl)`. A shot's `highlight` boxes the controls a step is about and darkens the rest, with a
number on each box where the page numbers its steps. Check markers against command files on any OS, without an editor:

```bash
python tools/docs_screenshots.py --markers
```

When a staged copy contains a `.cs` file, both the screenshot and soak drivers ask the editor to run
`script.compile` and `script.reload` before proceeding. The pair has a 20-minute deadline and must load at
least one class. Use the .NET SDK and keep sources under the project's assets. A staged `managed/Game.dll`
alone cannot satisfy the editor's build check.

If a step changes a script under `assets/`, wait for the build before taking the next picture. Use
`"until": "script.reloaded"` for a successful menu build or `"until": "script.compiled"` for a deliberate
compile error. The per-picture check compares file times and sizes under the literal `assets/` folder with
the state at the last observed compile. It does not follow a custom `assets_root`.

Taking pictures runs on Windows only and moves the real pointer, so nobody may use the mouse or keyboard while a run
goes. A run starts only when `python -I tools/desktop_idle.py` exits 0, checked just before each run: both of the
repository's self-hosted runners idle and five minutes with no mouse or keyboard input. Exit 1 means wait and 2 that
the tool cannot tell; a run starts on neither. It needs libjxl's `cjxl` and `djxl`, built once outside the engine,
in the folder `--jxl-tools` or the environment variable `CONJURE_JXL_TOOLS` names.

The site build serves every `.jxl` picture with a PNG copy, which `tools/docs_pictures.py` decodes with `djxl`. Once a
page shows a picture, `python tools/docs.py build` needs `CONJURE_JXL_TOOLS` too. The documentation CI step has no
`djxl` and builds with `CONJURE_DOCS_CHECK_ONLY=1`, which keeps the plain pictures; a build for the live site sets
`CONJURE_DOCS_DEPLOY=1`, which stops when `djxl` is missing or a conversion fails. The CI step also runs
`tools/tests/test_docs_screenshots.py`, `tools/tests/test_docs_window.py` and `tools/tests/test_docs_pictures.py`,
which use only the standard library. `tools/docs_window.py` also serves the editor's soak driver,
`tools/editor_soak.py`: after a change to it, run `tools/tests/test_editor_soak.py` as well, which CI runs in its tool
self-tests. The idle gate's tests, `tools/tests/test_desktop_idle.py`, run there too.

<a id="5-the-site"></a>

## The site

MkDocs Material supplies search, navigation, syntax highlighting, themes, and page tables of contents.
GitHub alerts use the admonitions plugin. Mermaid diagrams use fenced blocks labelled `mermaid`; images and
quotations use ordinary Markdown. The local site hook supplies metadata tables and linked code signatures.

`use_directory_urls: false` produces `site/handbook/engine/core/guides/containers.html` from
`docs/handbook/engine/core/guides/containers.md`, and `site/api/index.html` from `docs/api/index.md`. The live
preview resolves the same pages over HTTP.

Strict builds fail on warnings and page-rule violations, including broken local links and anchors. Pages absent
from `nav` fail the strict build. Internal source-only material is excluded from publication. Register all new pages beneath the correct document-set tab and in the relevant scope/index tables.

<a id="6-documentation-in-the-development-process"></a>

## Documentation in the development process

### Editing stylesheets and JavaScript

Edit `docs/assets/stylesheets/conjure-docs.css` for Conjure-specific styling. The full theme and palette are
`material-theme.css` and `material-palette.css` in the same directory. Readable scripts are under
`docs/assets/javascripts/`, including `material-theme.js` and `workers/search-worker.js`; language helpers are in
`lunr/languages/`. File names are stable, without content hashes or misleading minified suffixes.

`build` and `serve` copy those source files into `site/assets/` and retain your changes. Files edited directly
under `site/` are replaced on the next build. Missing source assets are imported from the pinned theme package;
existing ones are never restored over your edits. Use `assets --format` when you want to reformat your edits.
Copyright comments are retained, and the theme licence is included in `docs/assets/licenses/`.

The dark theme uses Futura Bk BT for body text, Prosto One (the face of the Conjure wordmark, hosted with the site)
for page titles and headings, and Fira Code for code. The title bar shows the Conjure wordmark over slowly drifting
ribbons in the page's accent, the tabs, and the search box with a switch beside it that stills the ribbons (the
choice is remembered, and the ribbons start still when the reader's system asks for reduced motion). A peak under
the tabs marks the open one and slides to the tab under the pointer. `tools/docs_theme/partials/header.html` holds
the title bar and `conjure-docs.js` draws the ribbons and the peak. The favicon is the wordmark's flame sprite drawn
for 16 pixels. Text is white (`#FFFFFF`) and code is grey (`#C8C8C8`). Links take the accent of their tab, so the
sets look distinctly different: blue (`#5CB8FF`, `#A6D8FF` under the pointer) on Create with Conjure pages, orange
(`#FFA800`, `#FFC24D` under the pointer) on Learn the Source, and white on the home page. Every page puts its
breadcrumb above the title, on the column edge; the breadcrumb names only the pages above it, so a set's home
page has none. Each page carries only its own branch of the side menu; the build writes the whole menu once to
`assets/navigation.json` and `conjure-docs.js` fills in the other groups, so every group drops down. The contents
panel marks the section being read with a bar in the
page's accent and folds away to a strip when its edge is clicked. `tools/docs_site.py` marks each page's tab, and
`conjure-docs.css` sets the accents. Futura Bk BT and Fira Code use locally installed fonts, with fallback families declared in
`conjure-docs.css`; Prosto One ships with the site in `docs/assets/fonts/`.

A public API change owes an update to the C++ guide that covers it, an implementation change owes one to the
relevant scope/module/header pages, and a change to what game makers see in the editor or in C# owes one to the
Create with Conjure pages. Documentation changes of their own write those pages: a code change lists them as DOCS
OWED in its completion report and commit body, and makes only the documentation edits that `docs.check`,
`docs.generated_up_to_date`, and the strict site build need
([Definition of done](contribution-workflow.md#definition-of-done) lists them). Documentation stays part of the
completion criteria for a change.
Report actual check/build results and outstanding findings; a finding owned elsewhere still means the check failed.

<a id="7-adding-a-page-step-by-step"></a>

## Adding a page, step by step

1. Choose the audience, topic, and page type. Create an unused path from its template.
2. Write the body with headers and tests open. Replace guidance comments with factual documentation.
3. Register `mkdocs.yml` navigation, the set/scope index, and any new glossary terms. Add sibling links where useful.
4. Run `python tools/docs.py check`, then `python tools/docs.py build`, and fix all findings and warnings.
5. Read `site/<path>.html` or the live preview. Inspect tables, code links, diagrams, and callout boxes.
6. Review and commit the page. A code change commits only the documentation edits the checks need, with its code;
   the pages it leaves owed are committed in documentation changes of their own.

## Related

- [Writing Documentation](writing-documentation.md#9-documentation-toolchain)
- [Testing and Benchmarks](../development/testing-and-benchmarks.md#10-labels)
- [Continuous Integration](../development/continuous-integration.md#2-the-matrix)

<a id="9-documentation-toolchain"></a>

## Documentation toolchain

The documentation is Markdown under `docs/`, published as one MkDocs Material site (`mkdocs.yml`), and
checked structurally by `tools/check_docs.py`. `tools/docs.py` wraps everything:

```bash
python tools/docs.py install      # creates .venv-docs and installs tools/docs_requirements.txt
python tools/docs.py serve        # live-reloading preview at http://127.0.0.1:8000
python tools/docs.py build        # mkdocs build --strict into site/ (broken links fail)
python tools/docs.py check        # links, alerts, the Create rule, scoped module pages
python tools/docs.py new --help   # create a draft from one of the four page templates
python tools/docs.py regenerate   # refresh authored pages and all public-header details
```

`tools/docs_requirements.txt` pins MkDocs, Markdown, PyMdown Extensions, Material, and the GitHub alerts plugin.
`.venv-docs/` and `site/` are ignored by git. `check` needs no virtual environment; it runs
`python -I tools/check_docs.py` and reports one line per problem: a broken relative target or Markdown anchor,
a forbidden Create with Conjure link destination, C++ on a Create with Conjure page, unsupported alert syntax, an
unfinished marker word, or a missing scoped handbook module page. Badges and a fixed page-length limit are not
required. See [Writing Documentation](writing-documentation.md#4-tooling) for the full contract.

<a id="contents"></a>
## Handbook Organisation

Learn the Source groups shared contributor guidance into Getting Started, Architecture and Design,
Development, Extensions, Contributing, and Project Reference. Each group has a directory and an `index.md`
overview. Engine and Editor remain separate implementation-reference scopes in the sidebar.

Put first-run instructions in Getting Started, and build presets, configurations, options, and private build
maintenance in Development. Keep procedural chapters focused and use links for shared reference information.
Use descriptive headings and the site's contents list instead of embedding a second contents list in a chapter.

When a page moves, update its authored links and retain its old URL as a redirect page. Set `redirect_to` to
its new relative Markdown path. If sections moved to different pages, use `redirect_fragments` to map the old
section anchors to their new relative links. The checker validates these destinations and their anchors.
Keep old anchors at the destinations so existing bookmarks still work; avoid redirect chains.
<!-- doc-content:body:end -->
