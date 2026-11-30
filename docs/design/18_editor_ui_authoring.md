# 18 - Editor UI authoring: the Widget Designer (concept)

Status: **Concept, for discussion with the owner. Not scheduled.** Nothing in this document is binding or planned. It
records an idea and the questions the owner must answer before any of it could be designed in earnest. Work could
start only after those answers (section 6) and after phase 5 of the widget kit, which delivers the widget catalogue
this idea stands on ([`04b_editor_widget_kit.md`](04b_editor_widget_kit.md) 3.16.9 and 3.16.11).

Added 2026-11-17 from the owner's future requirement for the editor (the widget kit is extendable, and module authors
make their own widgets) and from the owner's idea of a XAML-like format for editor UI. Two concepts were written and
judged: one markup-first, one visual-builder-first. The recommendation (section 3) takes the visual builder's product
shape and the markup concept's text format and its programmer and agent surfaces.

## Contents

- [1. The pitch: the Widget Designer](#1-the-pitch-the-widget-designer)
- [2. The XAML idea, reshaped](#2-the-xaml-idea-reshaped)
- [3. How the two concepts compared](#3-how-the-two-concepts-compared)
- [4. Shape of the idea](#4-shape-of-the-idea)
- [5. Phases](#5-phases)
- [6. Open questions for the owner](#6-open-questions-for-the-owner)
- [7. The link to the visual-scripting custom-node editor](#7-the-link-to-the-visual-scripting-custom-node-editor)
- [8. Risks](#8-risks)
- [9. What it leaves out](#9-what-it-leaves-out)

## 1. The pitch: the Widget Designer

**The idea.** Designers build editor panels and reusable widgets by dragging kit widgets onto a live canvas. They
bind data and actions by picking from lists, and preview the result in every theme, dock size and play state. The
editor saves a short, readable text file. Programmers edit the same file in their IDE, and agents write it over the
protocol. Every saved change appears live in the docked panel, even during Play. A module can ship tool panels with
no C++ at all.

**A designer's first ten minutes:**

1. **Start from a template.** File > New panel offers Tool panel, List and detail, Settings form, Inspector section
   or Stats board. It is docked and working before the designer touches it.
2. **Drag and arrange.** Widgets come from a palette drawn in the current theme. A field dragged from the Inspector
   arrives already bound; an entity dragged from the Hierarchy, or a command from search, becomes a binding or a
   button. Layout is auto layout only: Hug, Fill or Fixed, plus gap, padding and alignment, as in Figma.
3. **Bind by picking.** The data picker shows each value live ("currently 12") and greys out values of the wrong
   type.
4. **Wire buttons to commands.** Arguments come from forms built from each command's schema. A button disables itself
   while playing if its command is editing-only, and says why.
5. **Preview what breaks layouts:** all themes side by side; the Hierarchy (262), Inspector (340) and floating widths;
   editing, playing and paused; live, sample, empty or stress data. Try mode clicks through as a dry run.
6. **Fix problems in plain language,** each with a one-click fix: "'#ff0000' is not a colour role. Use **error**?"
7. **Make it reusable.** Select some widgets and choose Make widget to define its parameters, slots and events. It
   then appears in every palette across the project and its modules.

**What gets saved** (`board_tools.conjure-ui.xml`, an illustration of the format, not a specification):

```xml
<Panel version="1" name="board_tools" title="Board tools" icon="entity.group" dock="right">
  <Local name="mines" type="integer" default="10" min="1" max="63" remember="true"/>
  <Section id="rules" title="Rules" icon="entity.script">
    <Row id="mines_row" label="Mines"><NumberField id="mines" value="{local.mines}" edit="true"/></Row>
    <Field id="colour" label="Colour" bind="{selection.sprite.colour}"/>  <!-- undo, persist pin, play dot: free -->
  </Section>
  <Button id="regenerate" label="Regenerate" tone="accent" width="fill" command="grid_sweeper.regenerate"
          args="{ mines: local.mines }" confirm="Replace the board? One undo step brings it back."/>
</Panel>
```

**Guarantees:**

- Every document draws only through the widget kit, so it cannot look like stock ImGui and works in every theme by
  construction.
- Nothing runs without a click.
- Documents are editor-only and never exported.
- What cannot be undone is said out loud. Example: an external change to a file shows "Board tools reloaded: changed
  outside the editor".

## 2. The XAML idea, reshaped

- **Keep** what makes XAML good for layout: a nested element tree that reads like the UI, `{...}` bindings in
  attributes, named elements, code-behind reached by name, and sample data for design time. The owner reads diffs,
  programmers edit by hand, and agents write XML fluently. A UI tree in JSON is roughly twice the lines, full of
  brackets, and cannot hold comments.
- **Replace** XAML's runtime model and its name: no dependency properties, control templates, triggers, converters,
  resource dictionaries or `xmlns` type mapping. Conjure would build only a fraction of XAML, and the name invites WPF
  users to expect the rest. Call it **Conjure UI markup**: a small, closed vocabulary of kit widgets, theme roles and
  tokens; no hex colours and no cascade.
- **Demote** the text to second place: designers never need to open it, because the canvas is the front door. The
  in-memory document model is the contract, and a JSON tree form travels over the protocol, so the stored syntax could
  still change later without forking the runtime.

## 3. How the two concepts compared

Scores from 1 to 5.

| Criterion | Markup-first | Visual-builder-first | Why |
|---|---|---|---|
| Friendliness for designers | 4 | **5** | The visual builder draws on studied tools (Unity UI Builder, UMG, Figma, Blend, Godot, Qt Designer), ranks what a designer needs in the first hour, and offers pickers with live values, a dry-run Try mode, a semantic Changes view and usability sessions as a gate. Its designer arrives in its phase 2, the markup concept's in phase 4. The markup concept's best idea: drag a field from the Inspector to get a bound field. |
| Programmer escape hatches | **5** | 4 | Markup: handlers by name, typed models, native widgets, `ComponentEditor` (custom Inspector sections, the most common module need), markup editable by hand with schema completion, C# later. Visual builder: native widgets, data sources and commands only. |
| Authoring by agents | **5** | 4 | Markup: schema, read as source or tree, validate, edit operations with revisions, screenshot, inspect and invoke, so an agent can build *and test* a panel without a screen. Visual builder: documents travel as JSON argument objects. |
| Diffability | 4 | **5** | Visual builder: mandatory stable node ids, canonical member order, one member per line, a semantic diff by id. Markup addresses unnamed nodes by path, so moving one changes its address. |
| Hot reload | 4 | **5** | Both keep the last valid version and carry UI state across a swap. The visual builder also handles a module's library reload, asks Reload / Keep mine / Compare against unsaved designer edits, and says what cannot be undone. |
| Fit on the MVP kit | 4 | 4 | Both draw only through the kit and check their catalogue against it both ways. Both wrongly handed native widgets the raw ImGui context (corrected in 4.1). |
| **Total** | 26 | **27** | |

**Recommendation: the visual builder's product shape, with the markup concept's text format and its programmer and
agent surfaces grafted.**

- **From the visual builder:** the designer as the front door, built early and gated on usability; data sources as
  read-only commands with revisions, so nothing polls every frame; actions as commands, none run without a user
  gesture, and data sources that may not mutate (the safety rule for third-party UI-only modules); Make widget with
  parameters, slots and events, and variants as enum parameters; three-level versioning with migrations; the semantic
  Changes view; the dry-run Try mode; `editorUi` folders in `module.json` and UI-only modules; the tiny expression
  language.
- **From the markup concept:** XAML-flavoured XML as the stored text, with the JSON tree as the wire form; a schema
  (XSD) generated from the catalogue; `ComponentEditor` documents; `ui.inspect`, `ui.invoke` and `ui.screenshot`;
  dragging from the Inspector, Hierarchy, command search and asset browser; scene-path bindings that write through
  `component.set`, so undo, persist pins and play dots come free; handlers by name as the code-behind; a wiki page
  "For XAML, UXML and HTML users".

## 4. Shape of the idea

### 4.1 What it stands on

The widget kit is the only renderer. The kit's MVP owes this idea exactly one thing, the catalogue (3.16.9): one
description per widget with its props (kind, default, enum values, bindable and two-way flags), events, children,
summary and example, checked against the widgets in both directions. The palette, the property editors, the
validator and the generated schema all come from it. Widgets are already measure plus draw (3.16.1), which a document
layout pass needs. Native widgets that a module writes in C++ receive the kit's `widget_scope` and `painter`, never
the raw ImGui context, so documents keep the no-stock guarantee.

### 4.2 Documents

- **Kinds:** `Panel` (a dockable panel), `Widget` (a reusable composite) and `ComponentEditor` (a custom Inspector
  section for one component type, replacing or extending its generic fields; the Inspector keeps its persist pins,
  prefab marks and Add component).
- **Stored** as Conjure UI markup in `*.conjure-ui.xml`; carried over the protocol as a JSON tree; held in memory as
  one document model, which is the contract.
- **Diffable by construction:** every node has a stable id, members are written in a canonical order, one member per
  line, and the designer's Changes view diffs by id.
- **Closed vocabulary:** kit widgets, theme roles, type roles and metric tokens; no hex colours, no pixel values outside
  layout sizes, no styles that cascade.
- **Owners:** documents live with a module (its `editorUi` folders) or with the project (`<project>/editor_ui/`), are
  versioned with them, and are never cooked or exported.

### 4.3 Data and actions

- **Sources** are named, read-only queries over existing commands (`selection.get`, `play.state`, `play.persisted`,
  `scene.get_hierarchy`, `console.read`, `asset.list`, a module's own read-only command, ...). Each has a revision and
  is queried again only when its revision moves and a shown panel reads it.
- **Bindings** are `{...}` paths into sources, parameters and locals. Two-way bindings write through commands only: a
  scene path through `component.set`, so undo, play-mode persist and protocol parity stay structural.
- **Actions are commands.** Command flags drive the widget: an editing-only command disables its button while playing
  and the tooltip says why; a failed command shows its error under the widget and in the console. No command runs
  without a user gesture, and a data source may not mutate.
- **Expressions** are deliberately tiny: literals, paths, comparison and logic operators, `+ - * /`, `?:`, and a few
  functions (`len`, `empty`, `contains`, `fmt`, `first`). They are compiled once and type-checked. No assignments,
  loops, user functions or side effects: a need beyond that becomes a module command, or later a visual-scripting
  graph.
- **Locals** are UI state, like the selection (04_editor.md D12): not undoable; those marked `remember` persist per
  project beside `editor_layout.ini`.

### 4.4 Layout

Auto layout only: rows and columns with gap, padding, alignment and justification; each child Hug, Fill (with a
weight) or Fixed with optional minimum and maximum. An overlay container anchors children to corners (the Scene
view's chips) and is the only positioned layout. Layout is one measure pass plus one arrange pass, cached per
document revision, panel size, UI scale and the revisions of bindings that change lengths. Uniform-height lists,
trees and tables are clipped, keeping D11's 10,000-row guarantee.

### 4.5 Reuse and modules

- **Make widget** turns a selection into a widget: name and category; parameters exposed from inner properties, with
  defaults from the current values; slots from inner containers; events from inner actions. Instances store only what
  differs from the defaults; editing the widget updates every instance live. Variants are enum parameters, never
  copies. Renaming a widget or a parameter rewrites its uses across the project in one undoable step.
- **Native widgets** are C++ records a module registers (measure, draw, migrate, a property schema), drawn with the
  kit's `widget_scope` and `painter`.
- **Code-behind** is handlers by name: a document names a module command or handler, never inline code.
- **Modules:** `module.json` gains `"editorUi"` folders next to `"content"` (a 07_modules.md change: unknown keys only
  warn today). Their widgets join every palette as `<module>.<name>` and their panels join the Window menu with stable
  layout keys. A UI-only module is a manifest plus its `editor_ui/` folder. Using another module's widgets requires a
  dependency on it, and its version range is the boundary at which interface changes reach consumers.

### 4.6 The designer

A built-in module, opened as one large tab beside Scene and Game, laid out with the kit:

- **Palette** (searchable, by category, then project widgets and one group per module) and **Outline** (the node
  tree: reorder, re-parent, rename ids, hide, lock).
- **Canvas:** edit mode with Figma-style handles for size, gap and padding; Try mode, where commands are dry-run by
  default ("Would run grid_sweeper.regenerate {mines: 12}") with an explicit "Execute for real" toggle; frame presets
  for the dock sizes; a preview bar for theme, density, font size, play state, data (live, sample, empty, stress) and
  forced states (hover, held, disabled).
- **Properties** drawn from the catalogue's schemas; colour-like properties offer tones, never a colour picker.
- **Data** (the live source trees and the sample editor), **Problems** (rule, node and a fix action), **Changes** (the
  semantic diff by node id) and **Source** (the canonical text, read-only unless switched to edit).
- **Undo:** the recommended model is a working copy with its own history while the designer has focus, autosaved
  drafts, and Save as one editor history entry that is also a file edit under D21 (question 2).

### 4.7 Agents

Everything the designer does is a protocol command, so an agent can do anything a designer can. The family would be
`ui.*` (names indicative): the catalogue as a schema, the sources, list and read (source or tree), validate, write and
edit (all-or-nothing operations with inverses and an expected revision), delete, open a panel, and three that let an
agent check its own work without a screen: `ui.screenshot` (a PNG of one panel, also with `--offscreen`),
`ui.inspect` (every node's rectangle, value, enabled state and the reason it is disabled) and `ui.invoke` (click, set,
toggle or select a node as a user would). The `editor-ai-control` skill would gain a UI section with a "screenshot
before you report" step, the owner's look-before-showing rule.

### 4.8 Versioning and hot reload

- **Three levels of version:** the file format (migrated in memory on load), each widget type (a rename, removal or
  type change bumps it and ships a migration), and each composite widget's interface (a breaking change needs a bump
  and records its migration; an override on a removed parameter is listed under "Needs attention", never dropped).
- **Hot reload:** designer edits reach every open panel the next frame. External changes (git, an agent, a text
  editor) are picked up by a main-thread poll, the theme watch's pattern; an invalid file keeps its last valid version
  on screen with its problems listed; unsaved designer edits to the same file ask Reload / Keep mine / Compare. State
  survives by node id. Before a module's library unloads, every compiled document that points into it is dropped and
  its widgets draw a labelled placeholder until it is back.

## 5. Phases

The phases would start after the widget kit's phase 5.

| Phase | Delivers | Size |
|---|---|---|
| R1 | Runtime without a designer: format, catalogue, validation, document library and file watch, document panels, `ui.*` commands, module `editorUi` folders. Agents and programmers can ship panels from here. | about 9k to 11k lines |
| R2 | Designer v1, ending with usability sessions with the owner | about 10k to 12k |
| R3 | Custom widgets, `ComponentEditor`, versioning, native widgets | about 6k to 8k |
| R4 | Proof: the Persist panel rebuilt as a document, the Changes view, `ui.screenshot` | about 4k to 5k |

In total about 30k to 35k lines including tests.

## 6. Open questions for the owner

1. **Stored text.** XAML-flavoured XML (recommended), or JSON (no new dependency)? If XML: a pinned pugixml
   (recommended, a new dependency under AGENTS.md rule 9), or a strict parser of our own (about 800 lines)?
2. **Undo in the designer.** A working copy with its own undo, where Save is one editor undo entry and drafts autosave
   (recommended)? Or every designer edit in the global history?
3. **Try mode.** Should a click run commands for real, or dry-run by default (recommended)?
4. **Scope.** Editor-only by contract (recommended), or should the format be designed so game UI could adopt it later?
5. **Your node editor.** Should the "define an interface visually, then attach behaviour" core be shared with your
   visual-scripting custom-node editor? Recommended yes; section 7 explains.

## 7. The link to the visual-scripting custom-node editor

The owner plans a visual-scripting editor in which users define custom nodes: a title, tags, inputs and outputs, and
a body that is a sub-graph or a Script node. Visual scripting is out of scope today (04_editor.md section 11), but the
Widget Designer's Make widget solves the same problem: define an interface visually, then attach behaviour.

| Widget Designer | Custom-node editor |
|---|---|
| widget name and category | node title and tags |
| parameters with types and defaults | inputs with types and defaults |
| events | outputs (execution or data) |
| slots | sub-graph entry points |
| behaviour: commands and handlers by name | behaviour: a sub-graph or a Script node |
| instances store only overrides; "Needs attention" after a breaking change | node instances in graphs, the same problem |

The shareable core is the interface model and its life cycle: typed members with defaults, versions and migrations,
renames that rewrite every use in one undoable step, and the list of instances that need attention after a breaking
change. Sharing it means one implementation, one set of tests and one mental model for users; deciding it before R3
keeps the two formats from diverging. The expression language's limit points the same way: logic beyond a binding
becomes a module command, or later a graph.

## 8. Risks

| Risk | Impact | Mitigation |
|---|---|---|
| Scope growth (expected) | the kit turns into a general UI framework; authoring creeps into the kit's MVP | authoring stays out of the MVP apart from the catalogue; closed, versioned vocabulary; expressions limited by grammar; logic goes to commands, later to visual scripting |
| Third-party UI-only modules | destructive actions one click away | no command without a gesture; mutating data sources refused; the command named in every tooltip; a lint asks for `confirm` on destructive commands |
| Designer quality falls short | worse than writing code | usability sessions at the end of R2, before custom widgets |
| Native widgets bypass the kit | stock look in document panels | native callbacks receive `widget_scope` and `painter` only; the kit's stock-item counter reports per module |
| Reference screenshots of documents | golden images need the real-window test tier, still owed (04_editor.md 3.14) | `ui.screenshot` with `--offscreen` meanwhile |

## 9. What it leaves out

- Game UI, unless the owner's answer to question 4 says otherwise.
- XAML's runtime model: dependency properties, templates, triggers, converters, resource dictionaries.
- Styles, cascades and per-widget colours: themes stay roles (04_editor.md 3.15).
- Free positioning, except corner overlays.
- Assignments, loops and user functions in expressions.
- Animation and transitions.
