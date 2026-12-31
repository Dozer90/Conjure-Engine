[Create with Conjure](index.md)

# The UI registry
<!-- doc-template:chapter -->

<!-- doc-content:purpose:start -->
The UI registry is the list of screens your game creates. It is a JSON file in your project's `assets` folder whose
name ends in `.uiregistry.json`. Each entry gives a [UI document](ui-documents.md) a name, and your scripts reach the
screen by that name: an entry named `Hud` is `UI.Instances.Hud` in C#.

A project has one registry, or none. Without one, your game has no UI.
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
## A registry

```json
{
  "format": "conjure.ui_registry",
  "version": 1,
  "instances": [
    {"name": "Hud", "asset": "assets://ui/hud.ui.json", "create": "STARTUP"},
    {"name": "SecondHud", "asset": "assets://ui/hud.ui.json", "create": "STARTUP"}
  ]
}
```

| Member | Required | What it holds |
|---|---|---|
| `format` | yes | Always `"conjure.ui_registry"`. |
| `version` | yes | Always `1`. |
| `instances` | yes | The entries, one per screen the game creates. |
| `startScreen` | no | The name of the entry your game shows first ([The Start Screen](#the-start-screen)). |

Each entry of `instances`:

| Member | Required | What it holds |
|---|---|---|
| `name` | yes | The name your scripts use. |
| `asset` | yes | The [asset path](ui-documents.md#asset-paths) of a UI document in your project, such as `"assets://ui/hud.ui.json"`. |
| `create` | no | `"STARTUP"` (the default): the game creates the screen when it starts. |

A name follows the same rule as the names in a document: a letter or `_` first, then letters, digits and `_`, at most
64 characters, and not a C# keyword. Each name is used once.

One document may be listed twice, as `Hud` and `SecondHud` are above. Each entry is a screen of its own, with its own
values: a score your script writes to `Hud` does not change `SecondHud`.

## Add a Screen

Choose **Assets** > **Create** > **UI...**. **New UI** asks for a name and a folder, then makes the document and adds
it to the registry in one Undo step. Tick **Show this screen when the game starts** to make it the start screen as
well. To reach the screen from a script, [generate the code](generated-ui-code.md#generating-the-code).

## The Start Screen

A game can have one start screen. It is on the screen before the `OnCreate` of your first script runs, so a main menu
needs no script to appear. A script that shows another screen in `OnCreate` still decides what players see.

Choose it in **Start screen** on the **UI** page of [Project Settings](project-settings.md#ui). The list holds the
registry's screens and **None**. When an [agent](authoring-ui-with-an-agent.md#edit-one-registration) renames the
entry, it stays the start screen. Removing the entry leaves the game without one. A change you make while the game
plays counts from the next Play.

## Telling the project which registry to use

The project file names the registry in its `ui` section, beside the font that labels use when they name none:

```json
"ui": {
  "registry": "assets://ui/hud.uiregistry.json",
  "default_font": "engine://fonts/inter/inter.font.json"
}
```

You can set both on the **UI** page of [Project Settings](project-settings.md#ui), as **Registry** and
**Default font**. An empty `registry` means the game has no UI. [Fonts](fonts.md#text-with-no-font) explains the
default font.

If you haven't chosen a registry, `ui.create` selects `assets://ui/project.uiregistry.json` and creates
it if needed. By default the new document has no entry. Add `"register":true` to
[register a screen](authoring-ui-with-an-agent.md#register-a-screen) under its contract name in the same
Undo step.

For an existing document, use [Edit One Registration](authoring-ui-with-an-agent.md#edit-one-registration).
For example, you can change which file `Hud` uses without moving `SecondHud` or changing its values.

## When the screens are created

Every `STARTUP` entry is created when the game starts: when you press Play in the editor, or when your exported game
opens. They exist before any script's `OnCreate` runs, so a script can use them from its first method. They start
hidden, except for [the start screen](#the-start-screen). [Showing a screen and handling a
button](showing-a-screen.md) shows the others.

Each Play starts afresh: Stop removes the screens, and the next Play creates them again from the registry and the
documents as they are then.

If one entry's document cannot be loaded, the Console shows an error such as
`ui: 'Hud' of the UI registry creates no instance: ...`, and the other entries are still created. A registry that
cannot be found or read stops Play from starting
([When Play starts the game UI](showing-a-screen.md#when-play-starts-the-game-ui)).

## After you change the registry

Your scripts reach each entry through a C# property that the editor generates from the registry.
After you add, rename, remove, or change an entry, [generate the code](generated-ui-code.md) again
and compile your scripts.

## Repair Missing Screens

When `ui.registry.edit` or `ui.create` with `register` checks your changes, every entry left in the
registry must point to a UI document. A refusal lists each missing document by screen name and path.
The editor leaves the files alone.

If one link is broken, use `set_instance` to point it at the right document, or `remove_instance` if
you no longer want that screen. If several are broken, restore the missing documents or correct all
their paths together in the registry file. Then repeat the change.

## When a registry has a problem

The editor refuses to import a registry with a problem, and the Console shows an error that names the file, the line
and one of these codes:

| Code | Meaning |
|---|---|
| `UI_JSON_INVALID` | The file is not valid JSON. |
| `UI_SCHEMA` | A member is missing, unknown or of the wrong type, or `format` or `version` is not the one above. |
| `UI_REGISTRATION_NAME_INVALID` | A `name` breaks the naming rule. |
| `UI_DUPLICATE_NAME` | Two entries have one `name`. |
| `UI_ASSET_PATH_INVALID` | An `asset` is not an asset path. |
| `UI_ASSET_NOT_FOUND` | No asset has the path an `asset` names. |
| `UI_NOT_YET_SUPPORTED` | The registry uses part of the format that a later version of the engine supports. |

Not supported yet: `"create": "MANUAL"`, which would leave the screen for a script to create, and the top-level
members `profiles` and `dragTypes`.

If you build Conjure from source, [Documents and registries](../handbook/engine/ui/guides/documents-and-registries.md)
explains how the engine reads the registry.
<!-- doc-content:body:end -->
