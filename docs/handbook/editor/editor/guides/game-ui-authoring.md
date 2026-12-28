[Editor](../../../editor.md) → [Editor Architecture](../../editor.md) → [The editor](index.md)

# Game UI authoring and generated C#
<!-- doc-template:guide -->

|---|---|
| Name | Game UI authoring and generated C# |
| Module | Editor |
| `#include` | `conjure/editor/builtin_commands.h`, `conjure/editor/command_registry.h`, `conjure/editor/editor_error.h` |
| Overview | [Commands and Undo](../../commands-and-undo.md) |

<!-- doc-content:purpose:start -->
How the editor authors a game's UI: the four `ui.*` commands a client sends to create, read and edit UI documents and to
generate their C#, the generator that writes the C# facades scripts use, and the rule that keeps the engine's own
content read-only. `register_builtin_commands` (`conjure/editor/builtin_commands.h`) adds the commands to the
`command_registry` (`conjure/editor/command_registry.h`); their two error codes, `READ_ONLY_MOUNT` and
`UI_CONTRACT_NAME_TAKEN`, are in `conjure/editor/editor_error.h`. The rest is private to the editor:
`engine/src/editor/core/commands/commands_game_ui.cpp` (the commands),
`engine/src/editor/core/game_ui/game_ui_codegen.h` (the generator, namespace `conjure::editor::game_ui`) and
`engine/src/editor/core/commands/command_support.h` (`require_writable`, namespace `conjure::editor::support`). What a
document holds and how the runtime runs it is in [Documents and
registries](../../../engine/ui/guides/documents-and-registries.md) and [Running the game
UI](../../../engine/ui/guides/running-game-ui.md); what a script does with the facades is in [The C#
API](../../../engine/bindings/guides/csharp-api.md#the-game-ui).
<!-- doc-content:purpose:end -->

## Syntax

<!-- doc-content:syntax:start -->
A client creates a document, reads its revision, edits it and generates the C#:

```text
-> {"id":1,"cmd":"ui.create","args":{"path":"ui/hud","kind":"SCREEN"}}
<- {"id":1,"ok":true,"result":{"path":"assets://ui/hud.ui.json","contract":"Hud",
     "documentRevision":"da16f58227cbba37",...}}
-> {"id":2,"cmd":"ui.edit","args":{"path":"ui/hud.ui.json","expectedRevision":"da16f58227cbba37","ops":[
     {"op":"add_member","category":"PROPERTY","member":{"name":"Title","kind":"STRING","direction":"in","default":""}},
     {"op":"add_node","parent":"Root","node":{"type":"label","name":"TitleLabel"}},
     {"op":"bind","node":"TitleLabel","prop":"text","source":"Title"}]}}
<- {"id":2,"ok":true,"result":{"path":"assets://ui/hud.ui.json","contractChanged":true,"addedNodes":[2],...}}
-> {"id":3,"cmd":"ui.generate","args":{}}
```

The generator alone, as the editor's tests drive it:

```cpp
std::vector<ui::ui_diagnostic> diagnostics = {};
const core::result<std::vector<game_ui::generated_file>> generated =
  game_ui::generate_game_ui(fixture_input(), diagnostics);
CONJURE_REQUIRE_OK(generated);
const core::result<std::vector<game_ui::generated_file_state>> written =
  game_ui::write_generated_files(folder, generated.value());
CONJURE_REQUIRE_OK(written);
// One generation is one undo entry: the returned states put every file back.
CONJURE_REQUIRE_OK(game_ui::apply_generated_files(folder, written.value()));
```
<!-- doc-content:syntax:end -->

## At a glance

<!-- doc-content:at_a_glance:start -->
| You want to... | Use |
|---|---|
| Create a UI document (and, when `ui.registry` is empty, its registry and default font) | `ui.create {path, kind: "SCREEN", contract?}` |
| Read a document and its revision, the engine's included | `ui.get {path, form?: "TREE" or "SOURCE"}` |
| Change a document, all or nothing | `ui.edit {path, expectedRevision, ops}` |
| Write the C# facades into `assets://scripts/Generated/UI` | `ui.generate {}` |
| Generate from C++ (tools, tests) | `game_ui::collect_project_sources`, `generate_game_ui`, `write_generated_files` |
| Undo or redo a generation | `game_ui::apply_generated_files(folder, states)` |
| Refuse a write into the engine's or a module's content | `support::require_writable(context, assetPath)` before the first write |
<!-- doc-content:at_a_glance:end -->

## Variables and Properties

<!-- doc-content:variables:start -->
Types, fields, and state are described in the reference sections below.
<!-- doc-content:variables:end -->

<!-- doc-content:body:start -->
## The ui.* commands

`register_game_ui_commands` (in `commands_game_ui.cpp`, called by `register_builtin_commands` after the prefab
commands) adds four commands. All four need an open project, and the three that write need its asset database, so
in a cooked project they answer `NOT_AVAILABLE`. A path without a scheme is relative to `assets://`, a path must stay
inside its mount, and `ui.get` and `ui.edit` take only a path that ends in `.ui.json`.

| Command | Flags | Arguments | Result |
|---|---|---|---|
| `ui.create` | mutates, project, on disk | `path`, `kind` (`SCREEN`), `contract?` | `path`, `uuid`, `contract`, `documentRevision`, `registry`, `registryCreated`, `defaultFont` |
| `ui.get` | project, read-only | `path`, `form?` (`TREE`, the default, or `SOURCE`) | `path`, `revision`, `readOnly`, `form`, then `tree` or `source` |
| `ui.edit` | mutates, project, on disk | `path`, `expectedRevision`, `ops` | `path`, `uuid`, `documentRevision`, `contractChanged`, `addedNodes` |
| `ui.generate` | mutates, project, on disk | `restore?` (the form undo and redo send) | `written`, `removed`, `referenceAdded` |

`ui.get` is the one an inspect-only client may send. The three that write change files on disk, so an edit made
while playing stays after Stop ([The AI control protocol](ai-protocol.md#edits-while-playing)).

### Creating a document

`ui.create` appends `.ui.json` to a path that lacks it (`ui/hud` becomes `assets://ui/hud.ui.json`) and writes a
document with an empty root panel named `Root` and an empty contract. The contract is named after the path's stem in
PascalCase unless `contract` names one. It refuses, before writing anything:

- a path in the engine's or a module's content: `READ_ONLY_MOUNT` ([below](#the-engines-content-is-read-only));
- a `kind` other than `SCREEN` (the only kind this version creates), a path that already exists, or a contract name
  the document reader refuses: `INVALID_ARGS`, the reader's problems in `details.diagnostics`;
- a contract name the generated code or the UI library takes (`reserved_contract_name_reason`), or that another
  document of the project already uses, compared without case: `UI_CONTRACT_NAME_TAKEN`, naming the other document.

A document created while the project's `ui.registry` setting is empty brings the rest: `ui.create` writes the empty
registry `assets://ui/project.uiregistry.json` (unless that file exists already; `registryCreated` says which), sets
`ui.registry` to it, and sets `ui.default_font` to the engine font `engine://fonts/inter/inter.font.json` when it is
empty. A document created while `ui.registry` names a registry changes no setting, so a default font cleared on purpose
stays cleared. The next [export](../../../engine/engine/guides/export-and-diagnostics.md#the-game-ui-in-an-export) uses
that registry. Add the document to its `instances` to ship it with the registry.

One Undo removes the files the command created and restores
[the previous project settings](ai-protocol.md#project-settings-and-undo). Redo restores the same asset bytes
and `.meta` files, preserving the uuids.

### Reading and the revision

`ui.get` reads through the mount table, so it reads the engine's own documents as well. `revision` is the FNV-1a 64
hash of the file's bytes as 16 hexadecimal digits, and `readOnly` is true for a document no command writes to. Form
`TREE` answers the parsed JSON (`INVALID_ARGS` for a file that is not JSON, which form `SOURCE` still reads), form
`SOURCE` the text.

### Editing

`ui.edit` applies `ops` in order to the document at `expectedRevision`, all or nothing:

| Op | Arguments | Does |
|---|---|---|
| `add_node` | `parent`, `node`, `index?` | adds a node; the editor assigns its id, listed in `addedNodes` |
| `remove_node` | `node` | removes a node with its children, their bindings and their routes; not the root |
| `set` | `node`, `prop`, `value` | sets a property, `prop` a dotted path such as `layout.x.position`; `null` clears it |
| `bind`, `unbind` | `node`, `prop`, `source`, `convert?`, `mode?` / `node`, `prop` | binds a node property to a contract member, or removes the binding |
| `add_member` | `category` (`PROPERTY` or `EVENT`), `member` | adds a contract member; the editor assigns its id |
| `set_member`, `remove_member` | `member`, `values` / `member` | changes or removes a contract member, named by its name |
| `set_route` | `node`, `on`, `do` | routes a node's event to an action; `do` `null` removes the route |

A node is named by its id or its name. The refusals:

- a stale `expectedRevision` is `STALE_STATE`, with the current revision in `details.revision` and the message "read
  it again with ui.get";
- an empty `ops` is `INVALID_ARGS`; an op that fails stops the edit with the message `ops[<i>]: <reason>` and the
  index in `details.failedIndex` (`PATH_NOT_FOUND` for a node or member that does not exist, `INVALID_ARGS`
  otherwise);
- a document the ops leave invalid is refused with every problem in `details.diagnostics`, as `UI_CONTRACT_NAME_TAKEN`
  when one of them is a taken contract name, `INVALID_ARGS` otherwise.

Every mutating reply carries the dispatcher's own `revision`, the editor's change counter, so the document's is
answered as `documentRevision`: the next `expectedRevision`. `contractChanged` is true when the edit changed the
contract's hash: the C# is then stale until `ui.generate` runs, which `ui.edit` does not do. The undo label is
`Edit UI document '<path>'`.

### Moving And Deleting UI Assets

`asset_move_paths.cpp` visits each registry entry's `asset` and asks `document_asset_pointers` for the local
sites in a document. A typed path can survive in a stored form that the importer cannot yet run. The move
still follows it. A caption that happens to spell the same path stays text.

The usage scan in `asset_usage.cpp` also receives inherited sites and required widget sites. Edit a path
where the base widget stores it. `asset_resolution_edits.cpp` records the surviving derived widgets so
`asset_resolution_files.cpp` invalidates their cooked copies, including on Undo. If the scan cannot find
a writable source for an inherited use, it reports the dependency as uncertain.

When resolving a deletion or a missing file, a required widget site refuses Clear. A compatible replacement
can work there. The base named by `/extends` is a structural dependency. Keep it or move it with its users.
Replacing its name alone cannot check the derived widget's contract. See
[Stored Forms And Inheritance](../../../engine/ui/guides/documents-and-registries.md#stored-forms-and-inheritance).

### Generating The C#

`ui.generate` starts in `assets://scripts/Generated/UI`. To move the output, move the whole folder within the
project's assets. The command looks up `ui.contracts.json` in the asset database and writes beside it. It refuses
two manifests, or a manifest with `UiInstances.g.cs` present only in another folder.

1. `collect_project_sources` reads the project's UI documents, the configured registry, and the root
   `Game.csproj` for `RootNamespace` (default `Game`).
2. `generate_game_ui` prepares the output in memory. A contract name collision gives `UI_CONTRACT_NAME_TAKEN`.
   Other generator errors give `INVALID_ARGS`. Check `details.diagnostics` for the affected files and properties.
3. The command checks an existing root project for a `Conjure.Ui` reference, writes the generated files, and
   adds the reference there if needed. It updates the asset records and reports `written`, `removed` and
   `referenceAdded`. The template's `assets/**/*.cs` glob picks up the generated C# outside `bin` and `obj`.

A change makes one history entry, `Generate UI code`. Undo and redo use `restore` with file states, saved
metadata, and the project text when the reference changed. Restore follows the manifest if it moved and
falls back to the recorded folder if there is no manifest.

## The generator

`game_ui_codegen.h` takes a `codegen_input` with `rootNamespace`, `documents`, `bases`, and an optional
`registry`. The reader in `bases` supplies widget sources outside the document set. Each document supplies
`assetPath`, `id`, and `text`. The registry supplies `assetPath` and `text`. The editor passes
`document_resolver` to both the edit check and `generate_game_ui` so missing paths can reach
`details.diagnostics` before a write. When calling the generator directly, pass an asset resolver to
get the same checks. The output is a sequence of `generated_file` values with a name and text.

| File | Holds |
|---|---|
| `<Contract>.g.cs`, sorted by file name | the facade: a `readonly partial struct` implementing `global::Conjure.IUiContract<T>`, with `ContractHash`, `Instance`, `IsValid`, a property per exposed property (no setter for an `out` one), a Changed event per float, and a `UiEvent<TArgs>` per declared event with its `<Event>Args` struct nested |
| `UiInstances.g.cs` (`INSTANCES_FILE_NAME`) | `GeneratedUiInstances`: one C# 14 extension property of `UiInstances` per registration, in registry order (`UI.Instances.Hud`); empty without a registry |
| `GlobalUsings.g.cs` (`GLOBAL_USINGS_FILE_NAME`) | `global using <RootNamespace>;`, so a script in any namespace sees the generated types |
| `ui.contracts.json` (`MANIFEST_FILE_NAME`) | the manifest: format `conjure.ui_contracts`, version 1, and per facade its asset id, contract name, hash and file |

The output depends only on the input: the facades are sorted by file name, line ends are LF, every C# file opens with
`// <auto-generated/>`, and the facades and `UiInstances.g.cs` enable nullable references and name every engine type
fully qualified. The problems it reports, all at once:

- a document's own problems, as the document reader reports them;
- `UI_CONTRACT_NAME_TAKEN` for a contract name two documents share, compared without case (on each later document,
  naming the first), or one `reserved_contract_name_reason` refuses: `UiLibrary` (the UI library's namespace),
  `UiInstances`, `GlobalUsings`, `UiProfiles`, `GeneratedUiInstances`, and the Windows device names (`CON`, `NUL`,
  `COM1`...) that cannot name a file;
- `UI_MEMBER_RESERVED_NAME` for a member named like a member the facade declares or inherits (`ContractHash`,
  `Instance`, `IsValid`, `_instance`, `ToString`...) or like another event's `<Event>Args` type, and for a
  registration named like a member of `UiInstances` (`Get`, `ToString`...);
- `UI_ROOT_NAMESPACE_INVALID` for a `RootNamespace` that is not a C# namespace;
- the registry's own problems, and `UI_ASSET_NOT_FOUND` for a registration whose document is not in the input.

Any problem fails with `DOCUMENT_INVALID`, whose message has one line per problem, `file:line: code at 'pointer':
message` (without `:line` when the line is not known).

`write_generated_files(folder, files)` removes stale `.g.cs` files only when they start with
`// <auto-generated/>` followed by a line beginning `// Generated by conjure_editor`. It removes them before
writing changed outputs so a case-only rename works on a case-insensitive file system. The marker protects
unrelated files from cleanup. A file with the same name as a new output can still be replaced.

Each `generated_file_state` holds a name and the previous text, with no text for an absent file.
`apply_generated_files` applies saved states in reverse order and returns the states it replaced. A failed
change attempts to put earlier files back and reports a failed rollback. `generated_states_to_json` and
`generated_states_from_json` carry these states in history. The reader accepts only plain output names
(`.g.cs` or `ui.contracts.json`).

### Regenerating The Test Facades

`tests/editor/game_ui/test_game_ui_codegen.cpp` compares the generator output with two sets of C# files.
The tests use the editor test program's `--conjure-update-golden` option to write the source fixtures.
Select the relevant case, review the changed files, then run the same case without the option.

- `game_ui_codegen - committed test facades match the generator` checks
  `managed/Conjure.TestScripts/Generated/UI` for the original HUD.
- `game_ui_codegen - the five menu facades and registry match the playable example` uses the namespace
  `Game` and the documents `start`, `hud`, `pause`, `settings`, and `over` alongside the registry in
  `tests/ui/data/menus`. It expects seven C# files in `managed/Conjure.TestScripts/Generated/Menus`,
  including `GlobalUsings.g.cs` and `UiInstances.g.cs`.

The test project lists the files explicitly. Build it with the matching facades before exercising
`GameFlow.cs` through `tests/bindings/test_ui_menus.cpp`. The registry creates the instances before the
script subscribes. Allow a publication and a dispatch when checking a property change.

## The engine's content is read-only

The engine's own content is mounted read-only as `engine://`
([mounts](../../../engine/assets/guides/database-and-import.md#mounts)). `support::require_writable(context,
assetPath)` answers `READ_ONLY_MOUNT` when the path lies in a read-only mount of the asset database:

```text
'engine://fonts/inter/inter.font.json' lies in the read-only engine:// mount (the engine's content), which no command changes; make a copy under assets:// to change it
```

A module's content (`modules://<name>/`) gets the same code. Its mount is over another file system than the project's,
which is the one the commands write to:

```text
'modules://extras/hud.ui.json' lies in the modules:// mount (a module's content), which no command changes; edit the file in the module's own folder
```

A path of no known mount passes, so the command's own checks answer for it. Every command that writes asset files calls
it before its first write, and so changes nothing when it refuses: `ui.create`, `ui.edit`, `asset.set`, `asset.move`,
`asset.duplicate`, `asset.delete`, `asset.delete_folder`, `asset.restore`, `asset.create_folder`,
`asset.create_material`, `asset.import`, `asset.reimport` with an `importer`, `prefab.create`, `prefab.apply`,
`scene.save`, and `scene.save_as`. `ui.get` uses it for `readOnly`. `asset.reimport` without an `importer` still runs on
an engine asset: its output goes to the import cache, and the mount's `.meta` files are only read.

The asset commands read a record's source through its own mount's file system (`support::source_files`), since the
engine's content lies in a file system of its own. An `asset.delete` of a file no importer reads is undoable too: the
record is registered again without an import.
<!-- doc-content:body:end -->

## Functions

<!-- doc-content:functions:start -->
<a id="api-summary"></a>

| Signature (short) | Purpose |
|---|---|
| `void register_builtin_commands(command_registry &)` | adds the `ui.*` commands with every other built-in |
| `optional<string> game_ui::reserved_contract_name_reason(string_view name)` | why a contract cannot take a name whatever the other documents, or nullopt |
| `string game_ui::read_root_namespace(string_view projectFileText)` | a `Game.csproj`'s `RootNamespace`, `DEFAULT_ROOT_NAMESPACE` when it names none |
| `result<vector<generated_file>> game_ui::generate_game_ui(const codegen_input &, vector<ui::ui_diagnostic> &, const assets::asset_path_resolver & = {})` | every file of the folder, or `DOCUMENT_INVALID` with every problem |
| `result<codegen_input> game_ui::collect_project_sources(const asset_database &, const project_description &, const path &projectFolder, vector<ui::ui_diagnostic> &)` | the generation input of an open project |
| `result<vector<generated_file_state>> game_ui::write_generated_files(const path &folder, span<const generated_file>)` | make the folder hold the files; the earlier states |
| `result<vector<generated_file_state>> game_ui::apply_generated_files(const path &folder, span<const generated_file_state>)` | undo or redo a write |
| `json::document game_ui::generated_states_to_json(span<const generated_file_state>)`, `result<vector<generated_file_state>> generated_states_from_json(const json::value &)` | the states in an undo step |
| `result<void> support::require_writable(editor_context &, string_view assetPath)` | `READ_ONLY_MOUNT` for a path in the engine's or a module's content |
<!-- doc-content:functions:end -->

------------------------------------------

**See also:**

<!-- doc-content:related:start -->
- C++ guide: [The AI control protocol](ai-protocol.md), [Headless mode and the command model](headless-and-commands.md)
- C++ guide: [Documents and registries](../../../engine/ui/guides/documents-and-registries.md), [Running the game UI](../../../engine/ui/guides/running-game-ui.md), [The C# API](../../../engine/bindings/guides/csharp-api.md)
- 🛠 Handbook: [Commands and Undo](../../commands-and-undo.md)
<!-- doc-content:related:end -->
