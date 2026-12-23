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
| Write the C# facades into `scripts/Generated/UI` | `ui.generate {}` |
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

A document created while `project.json`'s `ui.registry` is empty brings the rest: `ui.create` writes the empty registry
`assets://ui/project.uiregistry.json` (unless that file exists already; `registryCreated` says which), sets
`ui.registry` to it, and sets `ui.default_font` to the engine font `engine://fonts/inter/inter.font.json` when it is
empty. A document created while `ui.registry` names a registry changes no setting, so a default font cleared on purpose
stays cleared. The next [export](../../../engine/engine/guides/export-and-diagnostics.md#the-game-ui-in-an-export)
uses that registry. Add the document to its `instances` to ship it with the registry.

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

### Generating the C#

`ui.generate` runs the generator over the open project and writes into `<project>/scripts/Generated/UI`, where the
game project's `**/*.cs` item compiles it with the scripts:

1. `collect_project_sources` gathers every UI document of the `assets` mount (each primary record whose path ends in
   `.ui.json`), the registry `ui.registry` names, and the `RootNamespace` of `scripts/Game.csproj` (`Game` when it
   names none).
2. `generate_game_ui` produces the files; any problem fails the command with nothing written, every problem in
   `details.diagnostics` (each `{code, file, pointer, line, message}`), as `UI_CONTRACT_NAME_TAKEN` when one is a taken
   contract name and `INVALID_ARGS` otherwise.
3. `write_generated_files` makes the folder hold exactly those files: `written` and `removed` name what changed.
4. An existing `scripts/Game.csproj` without a `Conjure.Ui` reference gains `<Reference Include="Conjure.Ui">`, after
   the `Conjure.Managed` reference or in an item group of its own, keeping the file's line ends and indentation
   (`referenceAdded`). A project file without `</Project>` is `INVALID_ARGS`.

The whole generation is one undo entry, `Generate UI code`; a generation that changes nothing records none. Undo and
redo send `ui.generate` with `restore`, the earlier states of the files and of `Game.csproj`.

## The generator

`game_ui_codegen.h` turns a `codegen_input {rootNamespace, documents, registry}` (each document a
`ui_document_source {assetPath, id, text}`, the registry an optional `ui_registry_source {assetPath, text}`) into
`generated_file {name, text}` values, in this order:

| File | Holds |
|---|---|
| `<Contract>.g.cs`, sorted by file name | the facade: a `readonly partial struct` implementing `global::Conjure.IUiContract<T>`, with `ContractHash`, `Instance`, `IsValid`, a property per exposed property (no setter for an `out` one), and a `UiEvent<TArgs>` per event with its `<Event>Args` struct nested |
| `UiInstances.g.cs` (`INSTANCES_FILE_NAME`) | `GeneratedUiInstances`: one C# 14 extension property of `UiInstances` per registration, in registry order (`UI.Instances.Hud`); empty without a registry |
| `GlobalUsings.g.cs` (`GLOBAL_USINGS_FILE_NAME`) | `global using <RootNamespace>;`, so a script in any namespace sees the generated types |
| `ui_contracts.json` (`MANIFEST_FILE_NAME`) | the manifest: format `conjure.ui_contracts`, version 1, and per facade its asset id, contract name, hash and file |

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

`write_generated_files(folder, files)` owns the folder's regular files that end in `.g.cs`
(`GENERATED_SOURCE_SUFFIX`) and `ui_contracts.json`; other files and subfolders are left alone. It removes every owned
file `files` does not name, then writes each file whose text differs, atomically, so a facade renamed only in case
survives on a file system that ignores case. It returns the earlier state of every file it changed
(`generated_file_state {name, text}`, no text for a file that did not exist), an empty list when nothing changed. It
is all or nothing: a failed write or removal is `IO_FAILURE` naming the file, after the files changed before it were
put back. `apply_generated_files(folder, states)` applies such states in reverse order and returns the states it
replaced, so applying its result redoes the change; a name the generator does not own is `INVALID_ARGUMENT` with
nothing changed. `generated_states_to_json` and `generated_states_from_json` carry the states in an undo step
(`[{"name": "Hud.g.cs", "text": "..." or null}]`), and the reader refuses any name that is not a plain file name the
generator owns, so an undo step never reaches outside the folder.

> [!NOTE]
> The facades of the test fixture's document, committed under `managed/Conjure.TestScripts/Generated/UI`, are pinned
> by the test `game_ui_codegen - committed test facades match the generator`. A change to the generator's output
> fails it until it is rerun with `--conjure-update-golden` and the new files are committed.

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

A path of no known mount passes, so the command's own checks answer for it. Every command that writes asset files
calls it before its first write, and so changes nothing when it refuses: `ui.create`, `ui.edit`, `asset.set`,
`asset.delete`, `asset.restore`, `asset.create_folder`, `asset.create_material`, `asset.import`, `asset.reimport`
with an `importer`, `prefab.create`, `prefab.apply`, `scene.save` and `scene.save_as`. `ui.get` uses it for
`readOnly`. `asset.reimport` without an `importer` still runs on an engine asset: its output goes to the import cache,
and the mount's `.meta` files are only read.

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
| `result<vector<generated_file>> game_ui::generate_game_ui(const codegen_input &, vector<ui::ui_diagnostic> &)` | every file of the folder, or `DOCUMENT_INVALID` with every problem |
| `result<codegen_input> game_ui::collect_project_sources(const asset_database &, const project_description &, const path &scriptsFolder, vector<ui::ui_diagnostic> &)` | the generation input of an open project |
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
