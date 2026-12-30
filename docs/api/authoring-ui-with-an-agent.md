[Create with Conjure](index.md)

# Authoring UI with an agent
<!-- doc-template:chapter -->

<!-- doc-content:purpose:start -->
An AI agent connected to the editor can write your game's [UI documents](ui-documents.md) and
register the screens your game needs. These five commands work together.

| Command | What it does |
|---|---|
| `ui.create` | Makes a new UI document. |
| `ui.get` | Reads a document, and its revision. |
| `ui.edit` | Changes a document, given the revision it read. |
| `ui.registry.edit` | Adds, changes, or removes one screen in the project's [UI registry](ui-registry.md). |
| `ui.generate` | Writes the [C# code](generated-ui-code.md) for every document and the registry. |

You can send them yourself too: type a command in the **AI Session** panel (**Window** > **AI Session**), such as
`ui.get {"path": "ui/hud.ui.json"}`, and press Enter. [The editor tour](editor-tour.md#ai-session) explains the panel.

A path with no mount is in your project's `assets` folder: `ui/hud.ui.json` is `assets://ui/hud.ui.json`.
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
## Making a document

```text
ui.create {"path": "ui/hud", "kind": "SCREEN"}
```

| Argument | Required | What it holds |
|---|---|---|
| `path` | yes | Where the document goes. `.ui.json` is added when the path does not end in it. |
| `kind` | yes | `"SCREEN"`, the only kind this version makes. |
| `contract` | no | The contract's name. By default, the file's name in PascalCase: `gameplay_hud` gives `GameplayHud`. |
| `register` | no | Set to `true` to register a screen under the contract name. Defaults to `false`. |

The new document has an empty contract and one element, a panel named `Root` that fills the screen and draws
nothing:

```json
{
  "format": "conjure.ui",
  "version": 1,
  "kind": "SCREEN",
  "nextNodeId": 2,
  "nextMemberId": 1,
  "contract": {
    "name": "Hud",
    "properties": [],
    "events": []
  },
  "root": {
    "id": 1,
    "type": "panel",
    "name": "Root"
  }
}
```

The answer gives the document's `path`, `uuid` and `contract`, its `documentRevision` for the first `ui.edit`, and the
project's `registry` and `defaultFont`.

### The project's first document

When the project has no registry selected, `ui.create` also sets the project up for UI.

- It selects `assets://ui/project.uiregistry.json` and creates the file if needed. The answer's
  `registryCreated` tells you whether the editor made a new file.
- If `ui.default_font` is empty, it sets it to the font that comes with the engine,
  `engine://fonts/inter/inter.font.json` ([The engine font](fonts.md#the-engine-font)).

Once the project names a registry, later documents keep both settings. By default, you get a document
without a screen. To make both at once, use [Register a Screen](#register-a-screen).

[Exporting](exporting.md#what-goes-into-the-pack) picks up the new registry immediately.
**Undo** takes back everything `ui.create` wrote in one step, including the
[changes to project settings](project-settings.md#how-the-window-works). If you have changed one of those files outside
the editor since, the project file included, Undo leaves them all as they are, and a warning in the Console says which
file it was.

`ui.create` refuses a path where a file already exists, a `kind` other than `"SCREEN"`, and a contract name it
cannot use (`UI_CONTRACT_NAME_TAKEN`): one another document of the project has, `Conjure`, `System`, or the name of
a Conjure type your scripts use, such as `Log`, `Time` or `Light`
([Name problems](generated-ui-code.md#name-problems)). The contract name comes from the file name unless you pass
`contract`, so a file named `log.ui.json` is refused: pass `contract` to keep the file name and give the document
another name.

## Register a Screen

For a new pause menu, give `ui.create` the extra argument `register`.

```text
ui.create {"path":"ui/pause","kind":"SCREEN","contract":"PauseMenu","register":true}
```

This creates the document and adds a `STARTUP` entry called `PauseMenu` in one Undo step. If another
entry has that name, the editor names its document and refuses the request. Choose another contract.
The screen starts hidden the next time you play. [Generate the code](#generating-the-code) and compile
your scripts to use `UI.Instances.PauseMenu` from C#.

## Edit One Registration

For the existing HUD document from [Making a document](#making-a-document), send this command instead.

```text
ui.registry.edit {"op":"set_instance","name":"Hud","asset":"assets://ui/hud.ui.json"}
```

The name must match exactly. `set_instance` changes the matching entry in place or adds a new one at
the end. The only creation option is `"create":"STARTUP"`, which is the default. If the registry file
is missing, the editor creates it at the project's chosen path or uses the
[first document settings](#the-projects-first-document).

To take the screen out of the game and keep its document, send just the operation and name.

```text
ui.registry.edit {"op":"remove_instance","name":"Hud"}
```

A missing name is refused. Removing the last entry leaves an empty registry. Each change takes one
Undo step. A reply with `changed: false` means nothing needed writing. After a change, run
`ui.generate` and compile the scripts again.

For a second edit, pass the last reply's `registryRevision` as `expectedRevision`. If the registry has
changed, the editor returns `STALE_STATE` and the current `details.revision`. Review the file before
trying again. The document revision from `ui.get` belongs to `ui.edit` only.

Both commands check the resulting list when you register a screen. If any document is missing, the
editor names every affected entry and path in `details.diagnostics` and leaves the files alone.
[Repair the missing entries](ui-registry.md#repair-missing-screens) before trying again.

## Reading a document

```text
ui.get {"path": "ui/hud.ui.json"}
```

| Argument | Required | What it holds |
|---|---|---|
| `path` | yes | The document, ending in `.ui.json`. |
| `form` | no | `"TREE"` (the default): the document as JSON. `"SOURCE"`: the file's text. |

The answer has the document in `tree` or `source`, its `revision`, and `readOnly`, which is `true` for a document that
comes with the engine, a plugin or a module ([Engine content is read-only](#engine-content-is-read-only)).

## Changing a document

`ui.edit` applies a list of operations to a document, in order. These are its arguments for one edit:

```json
{
  "path": "ui/hud.ui.json",
  "expectedRevision": "da16f58227cbba37",
  "ops": [
    {
      "op": "add_member",
      "category": "PROPERTY",
      "member": {"name": "Title", "kind": "STRING", "direction": "in", "default": ""}
    },
    {"op": "add_node", "parent": "Root", "node": {"type": "label", "name": "TitleLabel"}},
    {"op": "bind", "node": "TitleLabel", "prop": "text", "source": "Title"}
  ]
}
```

This adds a `Title` property, a label inside `Root`, and a binding that shows `Title` in the label.

| `op` | Its members | What it does |
|---|---|---|
| `add_node` | `parent`, `node`, `index` (optional) | Adds the element `node` to `parent`'s children, at `index` or last. |
| `remove_node` | `node` | Removes the element, its children, and their bindings and routes. The root cannot be removed. |
| `set` | `node`, `prop`, `value` | Sets a member of the element. `prop` is a dotted path such as `layout.x.position`; a `value` of `null` removes it. |
| `bind` | `node`, `prop`, `source`, `convert` (optional), `mode` (optional) | Adds a [binding](ui-documents.md#bindings). |
| `unbind` | `node`, `prop` | Removes a binding. |
| `add_member` | `category` (`"PROPERTY"` or `"EVENT"`), `member` | Adds a member to the contract. |
| `set_member` | `member`, `values` | Changes a member's other values, such as its `default`; not its `id` or `name`. |
| `remove_member` | `member` | Removes a member. |
| `set_route` | `node`, `on`, `do` | Sets a button's [route](ui-documents.md#routes); a `do` of `null` removes it. |

An operation names an element by its id or its `name`, and a member by its `name`. The editor gives new elements and
members their ids, so `node` and `member` carry no `id`, and `node` no `children`. The answer's `addedNodes` lists the
ids it gave.

An edit is all or nothing: if one operation fails, or the document it would leave has any problem, nothing changes.
The error says which operation failed (`details.failedIndex`), or lists every problem of the document
(`details.diagnostics`), with the codes of [UI documents](ui-documents.md#when-a-document-has-a-problem).

When you edit a menu, the editor checks its image, font, and asset paths before writing. A missing asset gives
`UI_ASSET_NOT_FOUND` in `details.diagnostics`. Fix the path and send the edit again.

Each edit is one step in the **History** panel, so **Undo** takes it back. If you have changed the document outside the
editor since, Undo leaves it as it is and a warning in the Console names it.

### Revisions

A revision is 16 hexadecimal digits that change whenever the document's file changes, by an edit, by hand, or by an
undo. `ui.edit` needs the revision of the document it is changing:

1. `ui.get` gives the document and its `revision`.
2. `ui.edit` sends that revision as `expectedRevision`.
3. The answer's `documentRevision` is the revision for the next `ui.edit`.

When the file changed since the agent read it, `ui.edit` fails with `STALE_STATE` and changes nothing; its
`details.revision` gives the current revision. Read the document again with `ui.get` before you edit it, so the edit
does not overwrite a change the agent has not seen.

The answer's `contractChanged` is `true` when the edit changed the contract. Then run `ui.generate`.

## Generating the code

```text
ui.generate {}
```

`ui.generate` writes the C# code for every document and the registry into `assets/scripts/Generated/UI/`, or into the
folder [you moved it to](generated-ui-code.md#the-files-it-writes). Its answer lists the files it wrote in `written` and
the files it removed in `removed`, and `referenceAdded` says whether it added the UI reference to `Game.csproj`.
[Generated UI code](generated-ui-code.md) explains the code and its name errors.

An open editor window compiles the new code by itself about a second later. An agent that wants to play at once sends
`script.compile` and then `script.reload`. In an editor without a window it always has to, because that one compiles
nothing by itself. `play.start` does not wait: it answers `BUSY` while the scripts are being compiled, and `STALE_STATE`
when they changed since the last build.

**Undo** and **Redo** of this step do not look for changes made outside the editor: they write over the generated files
it changed, and over `Game.csproj` when it added the UI reference.

## Engine content is read-only

The documents, fonts and other files that come with the engine are in the `engine://` mount. No command changes them:
`ui.create` and `ui.edit` there, and the asset, prefab and scene commands that write a file, fail with
`READ_ONLY_MOUNT`:

```text
'engine://ui/hud.ui.json' lies in the read-only engine:// mount (the engine's content), which no command changes; make a copy under assets:// to change it
```

`ui.get` reads engine documents, with `readOnly` set to `true`. To change one, copy it into your project's `assets`
folder.

The content of a plugin or module, under `modules://`, is refused in the same way. Edit those files in the plugin's own
folder.

If you build Conjure from source, [The AI control protocol](../handbook/editor/editor/guides/ai-protocol.md) lists
every command and its arguments.
<!-- doc-content:body:end -->
