---
name: write-docs
description: Write or update a Conjure documentation page, either a Create with Conjure page (for game makers, docs/api; no C++) or a Learn the Source page (the engineering handbook and the modules' C++ guides, docs/handbook), and check it. Use when a public header, a module or a workflow changes, when adding a module, or when asked to document anything for game makers or contributors.
metadata:
  last_updated: 11/12/2026
---

# Write documentation

Conjure has two Markdown document sets, published as one MkDocs site and readable on GitHub. The binding
design is `docs/design/16_documentation.md`; the contributor chapter is `docs/handbook/contributing/writing-documentation.md`.
Read both once. This skill is the procedure.

| Set | Directory | Reader |
|---|---|---|
| Create with Conjure | `docs/api/<page>.md` (today `index.md`, an interim landing, and `glossary.md`, a redirect stub) | people making games with Conjure: the editor, its layout, settings and customisation, C# scripting, screenshots, how-tos and tutorials, and the generated C# API reference (`docs/api/csharp/`) as its last section; no C++ and no engine internals |
| Learn the Source (the engineering handbook) | `docs/handbook/<chapter>.md`, scope → component → header → structure/class pages under `docs/handbook/<scope>/`, and each module's C++ guides in `docs/handbook/<scope>/<module>/guides/` | people working in the engine source; the only home for C++ |

The 66 pages under `docs/api/<module>/` are redirect stubs to the C++ guides that replaced them, kept so old links
still work: never edit them. The glossary of the C++ guides is `docs/handbook/project-reference/glossary.md`.

## Rules that the tools enforce

Contributor chapters are grouped under Getting Started, Architecture and Design, Development, Extensions,
Contributing, and Project Reference. Their overview pages live in each matching directory's `index.md` beneath
`docs/handbook/`: `getting-started/`, `architecture-and-design/`, `development/`, `extensions/`, `contributing/`,
and `project-reference/`. Dependency guides are beneath `project-reference/third-party-dependencies/`.
Keep first-run instructions short; detailed presets, configurations, build options, and private build directories
belong in Development. Give every group an overview and every chapter descriptive heading links.

Preserve moved URLs using a small Markdown redirect page with `redirect_to: relative/path.md` in its front matter.
For a split chapter, `redirect_fragments` is a JSON object mapping old section anchors to their new relative links.
Targets must exist, remain within the documentation, and lead directly to a canonical page, without redirect chains.
Retain old section anchors in the destination content. Redirects stay out of navigation and search; regeneration
must preserve their metadata and fallback links. Update authored links to canonical locations.

AGENTS.md and the code-lane skills cite design-note, `docs/ARCHITECTURE.md` and `docs/CONVENTIONS.md` sections,
D rows, repository paths, presets, and CI jobs; CTest `agents.skills_up_to_date` checks every citation (the reference
rules of `tools/generate_agent_skills.py`). Renumbering a cited section, removing a D row, moving a cited file,
turning a cited page into a redirect stub, or renaming a preset or CI job turns it red, so run
`python -I tools/generate_agent_skills.py --check` before every docs push and make the citing text follow.

- Links are relative and every target must exist (`mkdocs build --strict` and `check_docs.py` both fail otherwise).
- A Create with Conjure page never links into `docs/design/`, `AGENTS.md` or `engine/`. It may link into Learn the
  Source, for example one line pointing people who want to build from source there.
- A Create with Conjure page holds no C++. `tools/check_docs.py` fails a page under `docs/api/` (redirect stubs
  aside) on a C++ code block, `conjure::` or any other C++ scope name (`renderer::camera`; C#'s `global::` aside),
  `#include`, a `CONJURE_...` macro name, a C++ header or source file name
  (`.h`, `.hpp`, `.inl`, `.cpp` and the like) or an engine source path (`engine/`, `editor/`, `runtime/`,
  `managed/`, `tests/`, `tools/`, `cmake/` or `third_party/` followed by a folder).
- The C# API reference (`docs/api/csharp/`) is generated from the built C# SDK (`tools/docs_csharp.py`), so its
  comments land on Create pages and the rule above holds for them too. `check_docs.py` also scans every `///`
  comment of `managed/Conjure.Managed` against the publication policy and fails a ticket number, a commit hash, a
  work-lane label, "the owner" or a `build/` path. A published comment (the model's) also fails on the engine's
  layout: a "Mirror of" note, a byte size in parentheses, or a dotted engine name outside quotes
  (`conjure.renderer.light_data`, `scene.guid`). And it fails a type or member of the reference without a
  `/// <summary>` that `docs/generated/csharp_api_undocumented.txt` does not list. That list only shrinks.
- Every public header already has a generated header page in Learn the Source. A C++ guide names each header it
  covers by include path in a code span, e.g. `conjure/core/result.h`: `regenerate` builds the guide's `#include`
  row from those spans, and the page of each named header and of its types links the guide in its C++ guides row.
  No check requires a header to be named in a guide. Engine modules require `docs/handbook/engine/<module>.md`.
  The editor requires its application architecture page and every populated component overview.
- No `TODO`, `FIXME` or `XXX`.
- Callouts use GitHub alert syntax with these meanings and no other:

  | Syntax | Meaning |
  |---|---|
  | `> [!NOTE]` | background and context |
  | `> [!TIP]` | the better function or practice when this one is commonly misused |
  | `> [!IMPORTANT]` | the reader must do this for the feature to work |
  | `> [!WARNING]` | a gotcha: lifetimes, threading, frame ordering |
  | `> [!CAUTION]` | undefined behaviour or data loss if ignored |

## Rules that review enforces

- The code is the source of truth. Open the header and `tests/<module>/test_<header>.cpp` while writing.
  Generate short declarations from the actual source; never paste a whole header or invent a function
  or parameter. Use nested test files when the header belongs to an area within its module.
- C++ examples (in Learn the Source only) are complete, under 30 lines, compile against the real headers, follow
  `docs/CODE_STYLE.cpp` and copy their patterns from the tests. An example is mandatory where a function is only
  useful together with others (setup/teardown pairs, handles that must be checked, frame-ordering constraints).
- C++ guide tone: short sentences, easy to digest, no engine jargon without a link to the glossary
  (`docs/handbook/project-reference/glossary.md`), the simple facade first and the data-oriented escape hatch
  second. Handbook tone: precise and complete, detailed.
- Say it once: an explanation longer than a paragraph lives on one page and is linked from the others.
- British spelling, no emoji beyond prefixes; Oxford comma.
- All text should be formatted with appropriate line breaks if text block becomes too dense. Add graphs,
  diagrams, and images to assist in explanations where needed. Use quote markup when quoting something
  from a related page and a link to the relevant page + section it came from.

The engineering hierarchy is Scope → Component → Header → Structure/Class. Engine components are modules.
Editor components are Applications, Commands and Undo, Protocol, User Interface, and Widget Kit; the editor
application is not an Engine module in this documentation taxonomy. Ownership comes from `tools/docs_components.py`,
independently of build libraries and namespaces. Classify new editor root headers there explicitly.
Editor component overviews use `docs/handbook/editor/<component>.md`. Existing editor header/type URLs under
`editor/editor/` remain stable; their breadcrumbs and navigation use the owning functional component.
Use lower-case, hyphenated URLs for engine modules:
`docs/handbook/<scope>.md`, `<scope>/<module>.md`, `<scope>/<module>/<header>.md`, and
`<scope>/<module>/<header>/<type>.md`. A type page represents a fully defined struct/class, including nested
definitions. Forward declarations do not get pages. Editor-library headers belong to the Editor scope.

- Module pages contain metadata, purpose, an actual CMake dependency graph, a Headers table with File,
  Description, and Provides columns, Breakdown, Threading Model, Extension Points, and Testing.
  Rewrite legacy chapters against the current implementation instead of placing the old chapter inside
  Breakdown. Keep one header index and the site's generated contents hierarchy; omit embedded contents lists.
  Use descriptive section links instead of detached section numbers. Preserve approved authored regions on refresh.
- Editor component overviews use the module layout with Type set to Component and an Implementation row
  naming the actual libraries/application. Include the component's own header index and authored explanations.
  Do not fabricate CMake dependency graphs for functional groups. Preserve the combined editor architecture
  overview at `docs/handbook/editor/editor.md`, titled Editor Architecture with Type Application; its content
  describes `conjure_editor`, `conjure::editor_core`, `conjure::editor_kit` (with its `conjure::editor_kit_hooks`
  archive), and `conjure::editor_ui`, without a duplicate header index.
- The sidebar has sibling Learn the Source, Engine, and Editor sections. Contributor chapters and general
  workflows belong under Learn the Source. Engine lists modules; Editor lists components and Architecture.
  Scope landing pages list Modules for Engine and Components for Editor.
  Each primary heading is a collapsible parent. Its name opens its overview; its arrow toggles every descendant.
  Keep all three parent headings visible, with inactive groups collapsed by default. Do not use permanently
  expanded theme section styling for these parents. On desktop, place disclosure arrows before the page
  names, indent every nested level, and align leaf names with sibling names using the same arrow gutter.
  The site prunes the sidebar (`navigation.prune`): below the three parents a page carries only its open branch,
  and every other branch is a link to its first page, so a page stays small however large the handbook grows.
  The build also writes the whole menu once (`assets/navigation.json`, `tools/docs_site.py`), and
  `conjure-docs.js` swaps each pruned group of the open tab for its full version, so every group drops down.
- Header pages contain breadcrumbs, file/API metadata, purpose, and separate Structs and Classes indexes.
  Include only populated indexes. Put enums under Enumerations with a C++ block containing each complete
  definition, underlying type, enumerator, and explicit value. Keep enumerators in source order, including
  conditional branches; never sort them or infer values. Prefer a definition over a duplicate forward declaration.
  Group other declarations logically: Type Aliases, Concepts, Unions, Forward Declarations, Constants,
  Variables, Macros, and Functions. Use code blocks for declarations and Name | Type | Value | Description
  tables for namespace constants/variables. Preserve useful authored notes and stable symbol anchors.
- Type pages contain breadcrumbs, type/namespace/include/source/API metadata, Syntax, applicable inheritance
  and derived classes, Constructors, Destructors, Variables, Functions, and supported Operator Overloads.
  Use `N/A` when no source file exists. Omit inheritance/derived sections when inapplicable, and operator
  sections when there are no supported overloads. Omit every empty section and header-only table, including
  empty member sections and Implementation Notes. Retain meaningful restrictions and callouts even when no
  callable constructor remains; do not add filler text saying that nothing is declared.
- Variable tables use Access | Name | Type | Default | Description. Names, types, defaults, and code mentioned
  in prose use code formatting. Link Conjure types, functions, and overload references. An em dash means no
  explicit initializer; do not infer one. Table columns size automatically to their contents. Header listings
  keep filenames and provided type names intact; the Provides column must accommodate complete identifiers.
- Table headers share bold italic styling. Metadata labels are bold and non-italic, with visible row dividers.
- Group function overloads beneath one linkable H4 per name, nested under the access heading. The H4 itself
  toggles all signatures/descriptions; there is no separate Details line. Groups start collapsed, with compact
  spacing that expands when opened. Regular section headings have 50% more top spacing than the original layout.
- Keep every explicit access level, qualifier, default argument, and non-deleted member. Arguments appear on
  separate lines with four-space indentation. Constructor names/types do not gain artificial word breaks.
  Function code stays inside its code box. Do not repeat return-type rows in descriptions.
- Operators have a separate section after Functions and the same H4 grouping. Omit deleted operators and
  deleted constructor rows. Put their copy/move restrictions in an Important callout below Constructors.
  When both copy operations are deleted, use exactly: "Copy constructor and assignment has been deleted."
- Sort modules, headers, types, variables, functions, and derived classes alphabetically, ignoring case.
  Preserve the hierarchy, access groups, and source order among overloads of the same name.
- Use all five callout types with their documented meanings. Keep the coloured outline, tinted heading band,
  and matching icon, with readable dark-theme fonts and colours.
- Graphs show the selected module's direct dependencies in alphabetical Public (left) and Private (right)
  columns, aligned at the bottom. Omit relationships between those dependencies; their own pages show them.
  Merge each access group into one incoming trunk and small filled arrowhead. Put consumers in separate
  access groups directly below the selected module, without a Consumers heading or repeated Public/Private
  headings. Keep public routes solid and private routes dashed,
  with no routes through unrelated nodes or shared segments between access groups. Use inward-facing lower
  corner dots for grouped dependencies, short 45-degree branches, and transparent cut-outs in node fills and
  outlines around connection dots. Never paint gaps with a background colour. Retain the 2.5-unit connector
  width, radius-4 dots, radius-8 cut-outs, and `7 5` private-edge dash spacing. Lines start at the filled dot's
  centre with no separate solid stem; private lines use their dash pattern from that point onward.
  End connector strokes at the arrowhead base so no line extends past the arrow tip. Do not add a legend or
  explanatory caption below the graph, either inside the SVG or in the page. Layout references are not to scale.
- Published pages never cite internal planning/decision files, agent directives, rollout labels, or design
  decision identifiers. Explain the implementation directly, preserving meaningful technical constraints.
  The same holds for the `///` comments of the shipped C# SDK (`managed/Conjure.Managed`, including the summaries
  `tools/generate_native_api.py` emits into it): they reach game makers through `Conjure.Managed.xml` and their
  IDE's tooltips. `check_docs.py` scans them ("Rules that the tools enforce"); review keeps them in game makers'
  terms. Plain `//` comments are not published.
- Use Futura Bk BT, white body text, Fira Code with `#C8C8C8` code, Prosto One (regular weight, the wordmark's face,
  hosted in `docs/assets/fonts/`) for page titles and headings, and the tab's accent
  for links: blue `#5CB8FF` (`#A6D8FF` under the pointer) on Create with Conjure pages, orange `#FFA800`
  (`#FFC24D` under the pointer) on Learn the Source, white on the home page, so the sets look distinctly
  different. Apply the same fonts and the tab's accent to navigation, search, header, and footer. Tab labels are
  white until open or under the pointer, then wear their own accent; a peak under the tabs marks the open one.
  Every tab uses the handbook's sidebar: its groups are sibling, collapsible sections. The title bar shows the
  Conjure wordmark over drifting ribbons in the page's accent (`tools/docs_theme/partials/header.html`,
  drawn by `conjure-docs.js`, with a switch beside the search box that stills them) and no logo, site name or page
  title. Each set's home page is named after its tab, and every breadcrumb or link to a page uses that page's
  own title. Every page puts its breadcrumb above the title, on the column edge; a breadcrumb names only the pages
  above the page, never the page itself, so a set's home page has none; the favicon
  is the wordmark's flame sprite in its 16-pixel cut (`assets/brand/conjure-docs-favicon.svg`), and
  keep sticky sidebars within the content area so the footer cannot cover their links.
  Keep CSS and JavaScript sources readable, meaningfully named, and formatted with four spaces.

## Create with Conjure pages

- The reader makes games with Conjure and never opens the engine source: write in the terms of the editor
  (panels, menus, the viewport, settings) and of C# scripts. Examples are C# scripts and editor steps, with a
  screenshot of the editor wherever one helps.
- No C++ and no engine internals ("Rules that the tools enforce" lists what fails the check). How the engine
  works inside, and every C++ API, belongs in Learn the Source; link there instead of explaining it, for example
  in one line for people who want to build from source.
- Someone with an older project reads "What Changes for Existing Projects"
  (`docs/api/what-changes-for-existing-projects.md`). When a change makes an existing game look, sound, play, open, or
  export differently, add it there in the same change: what differs, and what to do about it.
- Pages are plain chapters for now: a title, a purpose region and a body region (template kind `chapter`), with
  the trail from the Create home page that `regenerate` writes. Page templates for Create come later. The
  generated C# API reference is the last section of the set (next section).

## Screenshots on Create pages

The editor pictures on Create pages are taken by `tools/docs_screenshots.py` (its docstring is the full reference),
never by engine code: AGENTS.md rule 12 keeps screenshot code out of the engine, so the tool drives the editor through
its protocol and the real pointer, and captures the window with Windows' own capture (`tools/docs_window.py`). Every
picture is the same editor: a 1920x1080 window, 100 % UI scale, the Midnight theme, a fresh user configuration and,
with a project, the default layout.

1. **Mark each picture** where it goes, on a line of its own:
   `<!-- screenshot: <page>/<id>: <what it shows>; <editor state> -->`. `<page>` is the page's path under `docs/api`
   without `.md`, and `<id>` is lower-case words joined by hyphens. The state says what a reader would need to get
   the same picture: the project and scene, the selection, playing or editing, the theme and the scale.
2. **Write the page's command file**, `docs/api/images/<page>/commands.json`: `{"project"?, "files"?, "vars"?, "requests"}`.
   - `project` is a project folder of the repository, copied into the run root; without it the editor starts on
     its start screen. `${work}` is the run root, where a page's `project.create` makes its project, which the tool
     then opens.
   - `files` places files in the run root before the editor starts, each in a folder of its own: a text, an empty
     folder (a name that ends in `/`, its text empty), or `{"copy": "<file of the repository>"}`.
   - `requests` are protocol requests (`{"id", "cmd", "args"}`) with shots and input among them. A shot is
     `{"shot": "<id>", "crop"?, "highlight"?, "focus"?, "ignore"?, "waitFrames"?, "cursor"?}`: `crop`, `highlight`
     and `ignore` hold `[x, y, width, height]` rectangles in window pixels, measured on a whole-window picture, since
     the editor cannot say where a panel is.
   - A picture that guides a step points at its control. `"highlight": [[x, y, width, height]]` puts an orange box
     around it and darkens the rest; `"focus": false` keeps the rest bright. Where the page numbers what to press,
     `{"rect": [x, y, width, height], "number": 1}` puts that number on the box. Crop to the panel, and leave about
     25 pixels around a numbered control, so that its number covers nothing.
   - What the protocol cannot do is input: `{"click": [x, y], "button"?}`, `{"move": [x, y]}`,
     `{"drag": [[x, y], [x, y]]}`, `{"text": "..."}` and `{"key": "enter"}`. Clicks, moves and drags move the real
     pointer. No modifier keys.
   - Put everything that depends on the scene (the project, entity names, Hierarchy or Assets row positions) in
     `vars` and use it as `${name}`, so another scene changes the vars and not every shot.
   - The tool refuses `view.screenshot`, `editor.quit`, `project.trust` and `project.open` in a command file.
3. **Write input the way a person moves.**
   - A click or a drag needs no `move` to its point first: the tool rests the pointer on the target for a frame
     before every press, since ImGui lets a tab, a table row or the viewport take a press only when the pointer
     was over it on the frame before.
   - A right-click menu opens with its top-left at the pointer.
   - Clear a text field by clicking in it, then `end` and a backspace for each character: the keys of
     `docs_window.KEYS` (End, Home, Delete, the arrows) move and edit as a person's do.
   - Close a floating panel with the control that opened it (the Window menu item toggles its panel), not Escape.
   - Wait for an input whose effect ends later with `"until"`, not a guessed `waitFrames`: Assets > Compile scripts
     builds in the background, so its click takes `"until": "script.reloaded"` (the built scripts are loaded) or,
     for a build meant to fail, `"script.compiled"` (its verdict). Only an event the editor sends after the input
     counts, the input's `waitFrames` follow it, and a page whose event does not come in 120 seconds fails.
4. **Check the markers and command files** on any OS; this starts no editor:
   `python tools/docs_screenshots.py --markers [PAGE ...]`. On a page with a command file, every shot must have a
   marker and every marker a shot, and a picture that no shot takes any more must be deleted. A page without a
   command file is not matched yet.
5. **Take the pictures** only when `python -I tools/desktop_idle.py` exits 0, checked just before each run (both
   self-hosted runners idle and five minutes with no input; 1 means wait, 2 that it cannot tell). A run moves the
   real pointer, so nobody may touch the mouse or keyboard while it goes; the run stops at its next step when anyone
   does, or when another window comes to the front. Taking runs on Windows on a logged-in desktop and needs:
   - an editor copied to a folder whose path holds no user name, passed as `--editor` (the Console shows the
     editor's own folder);
   - libjxl's `cjxl` and `djxl`, in the folder `--jxl-tools` or `CONJURE_JXL_TOOLS` names (built once outside the
     engine; the docstring says how);
   - a run root whose path holds no user name (`--run-root`).

   A picture is written as lossless JPEG XL, `docs/api/images/<page>/<id>.jxl`, only when it changed, and the tool
   lists what is new or changed.
6. **Have the maintainer review** every new or changed picture before it is committed. Look at each one yourself
   first, against its marker. Crop each picture to its subject (a menu with its title and any open submenu, a
   dialog, a panel or one section of it) with about 12 px around it and no dead space; background text or icons
   outside the subject may be cut at the crop's edge.
7. **Show the picture**: put `![<what it shows>](images/<page>/<id>.jxl)` on the line below its marker, and keep the
   marker. The site build (`tools/docs_pictures.py`, a MkDocs hook) serves each `.jxl` picture with a PNG copy that
   `djxl` decodes, so a local build of a page with pictures needs `CONJURE_JXL_TOOLS`, and a build for the live
   site sets `CONJURE_DOCS_DEPLOY=1` as well. CI's documentation job builds with `CONJURE_DOCS_CHECK_ONLY=1`,
   without the copies.

## The C# API reference

The reference documents every type a script can use: the public types of the `Conjure`, `Conjure.Components` and
`Conjure.Dod` namespaces, the exceptions the SDK throws at scripts, and every public type their declarations use.
It is generated in two steps:

```bash
python tools/docs.py csharp        # build the SDK and the model tool; write docs/generated/csharp_api.json
python tools/docs.py regenerate    # render docs/api/csharp/ and its group, last in the Create with Conjure tab
```

Run both after any change to the SDK's public API or its `///` comments: CTest `docs.csharp_model_up_to_date`
fails until the model matches the built SDK, and `docs.generated_up_to_date` until the pages match the model. Write
only inside a reference page's regions (`purpose` on the reference's home and namespace pages, `notes` on a type
page); improve a description in its `///` comment instead, where the IDE's tooltip shows it too. Write each comment
for game makers: what the member does and when to use it, in the terms of scripts and the editor. Name types and
members as C# writes them (`Camera.FieldOfView`); the reference links every name it knows, `<see cref>` included,
except a bare all-capitals type name in prose (today `UI`), which stays a word because it is so often the
abbreviation. To link such a type, write `<see cref="UI"/>`, a dotted name (`UI.Instances`) or `<c>UI</c>`.
The engine's side of a type (the C++ struct it mirrors, its size, why a field is padding) goes in a plain `//`
comment above the `///` block, where engine developers read it and the reference does not show it.

## Template: C++ guide

A module's C++ guides teach its public C++ API by topic, one topic per page, in
`docs/handbook/<scope>/<module>/guides/<topic>.md` (scope `editor` for the module `editor`, otherwise `engine`).
The template is `tools/docs_templates/guide.md`, marker kind `guide`; `docs/handbook/engine/core/guides/math.md`
is a complete example. `regenerate` writes the trail (the scope, the module and, where it exists, the module's
`guides/index.md`), the metadata rows and the section headings; write only inside the `doc-content` regions
(`purpose`, `syntax`, `at_a_glance`, `variables`, `body`, `functions`, `related`). The `#include` row lists every
`conjure/<module>/...h` include path the regions name in a code span, so name every header the guide covers that
way. Overview links the module page (for the editor, the owning component's overview).

````markdown
[<Scope>](../../../<scope>.md) → [<Module>](../../<module>.md) → [<Guide index title>](index.md)

# <Topic title>
<!-- doc-template:guide -->

|---|---|
| Name | <Topic title> |
| Module | <Module> |
| `#include` | `conjure/<module>/<header>.h`, `conjure/<module>/<other>.h` |
| Overview | [<Module>](../../<module>.md) |

<!-- doc-content:purpose:start -->
<One or two sentences: what this is for and when to use it. Name each covered header by include path.>
<!-- doc-content:purpose:end -->

## Syntax

<!-- doc-content:syntax:start -->
```cpp
#include "conjure/<module>/<header>.h"
// complete, short, compiles; copied from tests/<module>/test_<header>.cpp
```
<!-- doc-content:syntax:end -->

## At a glance

<!-- doc-content:at_a_glance:start -->
| You want to... | Use |
|---|---|
| ... | `function_name()` (`conjure/<module>/<header>.h`) |
<!-- doc-content:at_a_glance:end -->

## Variables and Properties

<!-- doc-content:variables:start -->
<The types, fields and state a user touches, or one line pointing to the sections below.>
<!-- doc-content:variables:end -->

<!-- doc-content:body:start -->
## <Free sections: one per task or concept, with callouts where they apply>

> [!WARNING]
> Lifetime, threading or frame-ordering gotcha.
<!-- doc-content:body:end -->

## Functions

<!-- doc-content:functions:start -->
| Function | Purpose |
|---|---|
| `function_name(args)` | ... |
<!-- doc-content:functions:end -->

------------------------------------------

**See also:**

<!-- doc-content:related:start -->
- [<Another guide>](<topic>.md)
- [<Module>](../../<module>.md)
<!-- doc-content:related:end -->
````

A module's `guides/index.md` (marker kind `guide-index`) is a chapter: the trail from the scope and the module,
the title, then a `purpose` region and a free `body` region. It introduces the module's guides and lists them with
the headers each covers. Where it exists, its title ends the trail of every other guide in the folder.

## Template: handbook scope page

````markdown
# <Chapter title>

<Purpose: what is the scope; when to use it.>

## Modules

| Module | Description |
|---|---|
| ... <include link to page> | ... |
````

## Template: handbook scope > module page

````markdown
<breadcrumbs>

# <title>

|---|---|
| Type | Module |
| Namespace | `<namespace>` |
| Include Folder Path | `<include path>` |
| Source Folder Path | `<source path>` |

<purpose>

## Dependency Graph

![<title> module dependencies](<dependency graph>)

## Headers

| File | Description | Provides |
|---|---|---|
<headers>

## Breakdown

<breakdown>

## Threading Model

<threading>

## Extension Points

<extensions>

## Testing

<testing>
````

## Template: handbook scope > module > header page

````markdown
<breadcrumbs>

# <title>

|---|---|
| File Path | `<include path>` |
| C++ guides | <links to the guides that name this header, or N/A> |

<purpose>

## Structs

| File | Description |
|---|---|
<structs>

## Classes

| File | Description |
|---|---|
<classes>

## Enumerations

### `enumeration_name`

```cpp
enum class enumeration_name : type {
    NONE = 0,
    VALUE_01,
    VALUE_02,
    COUNT
};
```

<other populated declaration groups and authored notes>
````

## Template: handbook scope > module > header > structure/class page

````markdown
<breadcrumbs>

# <title>

|---|---|
| Type | <type> |
| Namespace | `<namespace>` |
| Include File Path | `<include path>` |
| Source File Path | <source path> |
| C++ guides | <links to the guides that name the owning header, or N/A> |

## Syntax

```cpp
<syntax>
```

<inheritance>

## Constructors

<constructors>

## Destructors

<destructors>

## Variables

<variables>

## Functions

<functions>

<operators>
````

## Procedure

1. Pick the set, scope, module, and topic. Anything in C++ belongs in Learn the Source. A C++ guide can cover
   several headers; each engineering type page describes one complete definition beneath its owning header.
2. Create a missing Learn the Source page from the six supported page kinds. Commands never overwrite an existing
   file:

   ```bash
   python tools/docs.py new scope docs/handbook/engine.md --title "Engine"
   python tools/docs.py new module docs/handbook/engine/audio.md --module audio --title "Audio"
   python tools/docs.py new component docs/handbook/editor/protocol.md --scope editor --component protocol
   python tools/docs.py new header docs/handbook/engine/audio/audio-engine.md --module audio --header audio_engine.h
   python tools/docs.py new type docs/handbook/engine/audio/audio-engine/audio-engine.md --module audio --header audio_engine.h --symbol audio_engine
   python tools/docs.py new guide docs/handbook/engine/audio/guides/playing-sounds.md --module audio --header audio_engine.h
   ```

   For Editor header/type drafts, `--module editor` identifies the existing include directory; the component
   is inferred from the header, e.g. `--scope editor --module editor --header protocol/access_token.h`. A guide
   draft takes its scope from its module and must sit directly in that module's `guides/` folder.
   A Create with Conjure page has no draft command yet: write `docs/api/<page>.md` as a title and its text, and
   `regenerate` turns it into a chapter with `purpose` and `body` regions.

3. Write with the headers, implementations, CMake dependencies, and matching tests open. Keep explanations
   in the marked `doc-content` regions. Maintained text in `tools/docs_content/` supplies reviewed descriptions
   and module explanations; these are authoring inputs, not generated output. Never claim an example compiles
   unless it was checked against the real headers.
4. Register new pages in `mkdocs.yml`, the set index, and the glossary where relevant. Keep the Create with
   Conjure and Learn the Source tabs. A new Create page gets its entry in the Create with Conjure tab and a link
   from `docs/api/index.md`. For a new engine module, as in `add-engine-module` step 8, add the navigation entry
   only: the overview `handbook/engine/<name>.md` in the Engine section of the Learn the Source tab. `regenerate`
   refuses a module whose overview is not listed (`tools/docs_engineering.py`, `navigation`), and the strict build
   fails on a page left out of the navigation (`tools/docs_site.py` warns on omitted files).
   Regeneration registers header/type navigation under each module, and lists every C++ guide in a "C++ guides"
   group inside the module's generated block (the guide index first), so a guide needs no `mkdocs.yml` edit.
   Use scope, module, and header overview pages as clickable parent entries with separate expand/collapse
   arrows. Keep each overview first in its section's navigation data, but do not render it again as a child.
   List headers directly beneath their component, without a Headers dropdown. Type pages stay directly beneath
   their owning header.
5. Refresh computed pages, then check and build:

   ```bash
   python tools/docs.py regenerate                 # preserve authored text; refresh source metadata and indexes
   python tools/docs.py regenerate --check         # report drift without writing
   python tools/docs.py csharp                     # rebuild the C# API model after a C# SDK change, then regenerate
   python tools/docs.py check                      # links, anchors, alerts, publication policy, Create rule
   python tools/docs.py build                      # strict MkDocs build; install once with docs.py install
   python tools/docs.py assets --format            # format editable source CSS and JavaScript when changed
   ```

   Fix every finding and build warning. Generated pages do not modify this skill or internal design records.
   Regeneration must be repeatable; authored edits survive it. Run the documentation tests when changing tools.
6. Open `site/<path>.html` or run `python tools/docs.py serve`. Review typography, table widths, callouts,
   diagrams, heading disclosures, contents entries, and relative links. Search and site navigation must work.
7. Commit after the repository's required review and validation. A code change commits only the documentation
   edits the checks need (AGENTS.md section 6) with its code, under a `<module>: ...` subject, and lists every other
   page as DOCS OWED; the docs lane commits the pages it writes under a `docs: ...` subject. Documentation remains
   part of the definition of done.

## Report

State which pages and tools changed, which checks/builds/examples ran, and any remaining findings or limits.
