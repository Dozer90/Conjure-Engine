[Create with Conjure](index.md)

# UI documents
<!-- doc-template:chapter -->

<!-- doc-content:purpose:start -->
A UI document describes one screen of your game's user interface: the elements it draws, the values your C# scripts
give it, and the events it raises when the player clicks. It is a JSON file in your project's `assets` folder whose
name ends in `.ui.json`, such as `assets/ui/hud.ui.json`. When you save it, the editor imports it like any other asset.

A document does nothing on its own:

- [The UI registry](ui-registry.md) names the documents your game creates when it starts.
- [Generated UI code](generated-ui-code.md) gives your scripts a C# type for each document.
- [Showing a screen and handling a button](showing-a-screen.md) puts a screen in front of the player.

You can write a document by hand in any text editor, or have an agent write it through the editor
([Authoring UI with an agent](authoring-ui-with-an-agent.md)). This page describes version 1 of the format, the one
this version of the engine reads. [UI elements](ui-elements.md) describes the elements and their layout in detail.
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
## A whole document

This document is a small score display. Scripts set `Score`, `MaxScore` and `Paused`; the screen raises
`PauseRequested` when the player clicks its button:

```json
{
  "format": "conjure.ui",
  "version": 1,
  "kind": "SCREEN",
  "nextNodeId": 8,
  "nextMemberId": 5,
  "contract": {
    "name": "ScoreHud",
    "properties": [
      {"id": 1, "name": "Score", "kind": "INT", "direction": "in", "default": 0},
      {"id": 2, "name": "MaxScore", "kind": "INT", "direction": "in", "default": 200},
      {"id": 3, "name": "Paused", "kind": "BOOL", "direction": "in", "default": false}
    ],
    "events": [
      {"id": 4, "name": "PauseRequested", "payload": []}
    ]
  },
  "root": {
    "id": 1,
    "type": "panel",
    "name": "Root",
    "colour": [0.02, 0.025, 0.035, 1],
    "children": [
      {
        "id": 2,
        "type": "panel",
        "name": "Backdrop",
        "colour": [1, 1, 1, 0.08],
        "layout": {
          "x": {"anchor": [0, 1], "insets": [24, 24]},
          "y": {"anchor": 0, "position": 24, "size": {"mode": "FIXED", "value": 136}},
          "pivot": [0, 0]
        }
      },
      {
        "id": 3,
        "type": "image",
        "name": "Icon",
        "colour": [0.95, 0.75, 0.2, 1],
        "layout": {
          "x": {"anchor": 0, "position": 48, "size": {"mode": "FIXED", "value": 48}},
          "y": {"anchor": 0, "position": 44, "size": {"mode": "FIXED", "value": 48}},
          "pivot": [0, 0]
        }
      },
      {
        "id": 4,
        "type": "label",
        "name": "ScoreLabel",
        "text": "Score",
        "size": 40,
        "colour": [1, 1, 1, 0.85],
        "layout": {
          "x": {"anchor": 0, "position": 120, "size": {"mode": "FIT"}},
          "y": {"anchor": 0, "position": 44},
          "pivot": [0, 0]
        }
      },
      {
        "id": 5,
        "type": "image",
        "name": "ScoreBar",
        "colour": [0.3, 0.8, 0.4, 1],
        "layout": {
          "x": {"anchor": [0, 1], "insets": [48, 0]},
          "y": {"anchor": 0, "position": 116, "size": {"mode": "FIXED", "value": 20}},
          "pivot": [0, 0]
        }
      },
      {
        "id": 6,
        "type": "label",
        "name": "PauseLabel",
        "text": "Playing",
        "size": 32,
        "layout": {
          "x": {"anchor": 1, "position": -136, "size": {"mode": "FIT"}},
          "y": {"anchor": 0, "position": 52},
          "pivot": [1, 0]
        }
      },
      {
        "id": 7,
        "type": "button",
        "name": "PauseButton",
        "colour": [0.85, 0.3, 0.3, 1],
        "layout": {
          "x": {"anchor": 1, "position": -48, "size": {"mode": "FIXED", "value": 64}},
          "y": {"anchor": 0, "position": 40, "size": {"mode": "FIXED", "value": 64}},
          "pivot": [1, 0]
        }
      }
    ]
  },
  "bindings": [
    {"node": 4, "prop": "text", "source": "Score", "convert": [{"fmt": "Score {0, number}"}]},
    {"node": 5, "prop": "layout.x.anchor.end", "source": "Score", "convert": [{"ratio": "MaxScore"}]},
    {"node": 6, "prop": "text", "source": "Paused", "convert": [{"select": {"true": "Paused", "false": "Playing"}}]}
  ],
  "routes": [
    {"node": 7, "on": "clicked", "do": [{"do": "emit", "event": "PauseRequested"}]}
  ]
}
```

What it shows:

- `ScoreLabel` reads **Score 1,250** when `Score` is 1250.
- `ScoreBar`'s right edge follows `Score / MaxScore`, so the bar fills as the score grows.
- `PauseLabel` reads **Paused** or **Playing**, following `Paused`.
- A click on `PauseButton` raises `PauseRequested`, which your script handles.

The root panel here fills the screen in a dark colour, so it hides the scene behind it. Leave out the root's `colour`
to draw nothing there: a panel is transparent by default.

## The top level

| Member | Required | What it holds |
|---|---|---|
| `format` | yes | Always `"conjure.ui"`. |
| `version` | yes | Always `1`. |
| `kind` | yes | Use `"SCREEN"` for the base screen or `"MODAL"` for a menu over it. |
| `nextNodeId` | yes | The id the next new element takes: one more than the largest element id used. |
| `nextMemberId` | yes | The id the next new contract member takes: one more than the largest member id used. |
| `contract` | yes | The name of the screen and the members your scripts use: [The contract](#the-contract). |
| `root` | yes | The root element, which holds every other element: [Elements](#elements). |
| `bindings` | no | How property values reach elements: [Bindings](#bindings). |
| `navigation` | no | `"PASSIVE"` or `"CAPTURE"`. A screen starts passive. A modal always takes navigation. |
| `blocksInput` | no | Block pointer presses and scrolling through this layer. Starts on for a modal and off for a screen. |
| `defaultFocus` | no | The number of the control to focus first. |
| `routes` | no | Which actions a control or input runs. See [Routes](#routes). |

Give a modal a way out. Set `"closeOnBack":true` to dismiss it, use `"back":{"emit":"ResumeRequested"}` to
ask your script to act, or declare `"exit":"BACKEND"` if the game controls the exit. [Making Game Menus](game-menus.md)
uses the first two options. A button that closes the menu or raises an event counts as well. A modal with none of
these is refused with `UI_MODAL_NO_EXIT`.

A missing or wrong `format` or `version` stops the check there. The members at the top of the document are checked
first, so an unknown member there, or one a later version supports, is reported too; nothing after the header is. A
`version` above 1 is `UI_UNSUPPORTED_VERSION`: the document was written for a newer engine. The other wrong values are
`UI_SCHEMA`.

### Ids

Every element has an `id`, and so does every member of the contract. Ids are whole numbers from 1 up to one less than
`nextNodeId` (for elements) or `nextMemberId` (for members); elements and members count separately. Two elements
with one id, or two members with one id, are `UI_DUPLICATE_ID`. When you add an element by hand, give it the value of
`nextNodeId` as its id and add one to `nextNodeId`. Members work the same way with `nextMemberId`.

Bindings and routes name elements by id. Scripts name members by name.

### Names

The contract's name, its members' names and the elements' `name` values follow one rule: a letter or `_` first, then
letters, digits and `_`, at most 64 characters, and not a C# keyword such as `class` or `event`. Anything else is
`UI_NAME_INVALID`. The names become C# names in [Generated UI code](generated-ui-code.md).

One name is used once in a document: the contract, its members and the elements share it, and a name used twice is
`UI_DUPLICATE_NAME`. A member named like the contract is `UI_MEMBER_RESERVED_NAME`.

Every element, member, binding and route may also have `notes`, a string for you. The engine ignores it.

## The contract

The contract is what your scripts see of the screen: its `name`, its `properties` and its `events`. The editor turns
it into a C# type of the same name ([Generated UI code](generated-ui-code.md)).

### Properties

A property is a value the screen shows or produces, such as a score:

```json
{"id": 3, "name": "PlayerName", "kind": "STRING", "direction": "in", "default": "Player", "maxBytes": 32}
```

| Member | Required | What it holds |
|---|---|---|
| `id` | yes | The member's id. |
| `name` | yes | Its name, which your scripts use. |
| `kind` | yes | The kind of value: see the table below. |
| `direction` | no | Who writes it: `"in"`, `"out"` or `"shared"` (the default). |
| `default` | yes | The value it has when the screen is created. |
| `maxBytes` | no | For a `STRING` only: the space the screen keeps for its text, 1 to 65536 bytes, 256 by default. |

| `kind` | C# type | `default` is written as |
|---|---|---|
| `BOOL` | `bool` | `true` or `false` |
| `INT` | `int` | a whole number that fits in 32 bits |
| `FLOAT` | `float` | a number |
| `COLOUR` | `Color` | `[r, g, b, a]`, four numbers in linear colour |
| `STRING` | `string` | a string no longer than `maxBytes` |
| `ASSET` | `AssetId` | an asset path such as `"assets://ui/portrait.png"`, or `""` for none |

`direction` says who writes the value:

| `direction` | Your scripts | The screen |
|---|---|---|
| `"in"` | read and write it | only reads it |
| `"out"` | only read it | writes it |
| `"shared"` | read and write it | reads and writes it |

An editable slider can write a `FLOAT` that is `"shared"` or `"out"`. A script can also set a shared value.

A `STRING` default longer than `maxBytes` is `UI_SCHEMA`. A script may still write longer text, up to 64 KiB.

### Events

An event is something the screen tells your scripts, such as a click:

```json
{"id": 4, "name": "PauseRequested", "payload": []}
```

An event has an `id` and a `name`. Its `payload` is always the empty list `[]` in this version, so you can leave it
out. A route raises the event ([Routes](#routes)), and your scripts subscribe to it
([Showing a screen and handling a button](showing-a-screen.md)).

## Elements

The `root` element can hold others in its `children` list. Here are the types used in the score and menu examples.

| `type` | What it draws | Its own members |
|---|---|---|
| `panel` | a rectangle in its colour; it holds other elements | `children` |
| `image` | a picture, or a rectangle in its colour | `image` |
| `label` | text | `text`, `font`, `size` |
| `button` | a control the player can click or confirm | `children`, `enabled`, `states` |
| `stack` | a row or column of children | `axis`, `gap`, `alignItems`, `justify`, `children` |
| `slider` | a horizontal value control | `min`, `max`, `step`, `keyStep`, `value`, `enabled`, `states`, `knobWidth`, `trackHeight`, `trackColour` |

Give each element an `id` and a `type`. Use `name`, `notes`, `layout`, and `visible` as needed. Every
type here except `stack` can have a `colour`. A member on the wrong type can give `UI_SCHEMA`. A document holds at most
65,534 elements, nested at most 64 deep.

[UI elements](ui-elements.md) describes each type, its defaults, the layout and the clicks.

### Slider Appearance

The knob divides the track into a filled part on the left and an unfilled part on the right.
Use `colour` for the filled part. These three optional settings let you change the rest.

| Setting | What to give it | Effect |
|---|---|---|
| `knobWidth` | A positive, finite number in reference units | Sets the width of the white knob, up to one fifth of the control's width. The knob fills the inner height. |
| `trackHeight` | A positive, finite number in reference units | Sets the thickness of the bar, up to the inner height. On its own it keeps the original knob and travel. |
| `trackColour` | Four linear colour values `[r, g, b, a]` | Replaces the grey on the right. The colour fades with the slider's opacity and stays independent of state fills. |

With either size set, the bar runs across the control with five units of space on each side.
The same space above and below leaves room for the focus ring. With only `knobWidth`, the bar keeps
its original thickness. Leave out both sizes to keep the square knob and thin bar. A control too small
for the inset also uses those defaults. See the [volume slider](game-menus.md#share-the-volume-setting).

## Bindings

A binding makes an element follow a property: whenever the property changes, the element changes with it.

```json
{"node": 4, "prop": "text", "source": "Score", "convert": [{"fmt": "Score {0, number}"}]}
```

| Member | Required | What it holds |
|---|---|---|
| `node` | yes | The id of the element. |
| `prop` | yes | What the binding sets on the element: see the table below. |
| `source` | yes | The name of a property of the contract. |
| `convert` | no | A list of up to 8 converters that turn the property's value into what `prop` takes. |
| `mode` | no | `"ONE_WAY"` displays the property. Use `"TWO_WAY"` for an editable slider bound to an unconverted `FLOAT` with direction `shared` or `out`. |

| `prop` | On | Takes |
|---|---|---|
| `visible` | every element | `BOOL` |
| `colour` | an element that takes a colour, such as a panel | `COLOUR` |
| `opacity` | every element | `FLOAT` |
| `value` | a slider | `FLOAT` |
| `font` | a label | `ASSET` |
| `enabled` | a button or a slider | `BOOL` |
| `text` | a label | `STRING` |
| `image` | an image | `ASSET` |
| `layout.x.anchor.start` | an element whose x axis stretches | `FLOAT` from 0 to 1 |
| `layout.x.anchor.end` | an element whose x axis stretches | `FLOAT` from 0 to 1 |
| `layout.y.anchor.start` | an element whose y axis stretches | `FLOAT` from 0 to 1 |
| `layout.y.anchor.end` | an element whose y axis stretches | `FLOAT` from 0 to 1 |

For a [bar fixed at the right](recipes.md#a-health-bar), leave the x end at 1 and bind the start to `1f - fraction`.

The property's kind, after its converters, must be what `prop` takes; otherwise the binding is `UI_KIND_MISMATCH`.
An element that is not in the document is `UI_UNKNOWN_NODE`, a `prop` the element does not have is
`UI_BIND_TARGET_INVALID`, a `source` that is not a property is `UI_UNKNOWN_MEMBER`, and a second binding of the same
`prop` on one element is `UI_DUPLICATE_BINDING`.

### Converters

Each converter is an object with one member. They run in order, each taking the value the one before gave.

| Converter | Takes | Gives | What it does |
|---|---|---|---|
| `{"fmt": "Score {0}"}` | `BOOL`, `INT`, `FLOAT` or `STRING` | `STRING` | Puts the value into the text in place of `{0}`. |
| `{"ratio": "MaxScore"}` | `INT` or `FLOAT` | `FLOAT` | Divides the value by the property named, or by a number above 0, and keeps the result between 0 and 1. |
| `{"select": {"true": "Paused", "false": "Playing"}}` | `BOOL` | what `prop` takes | Gives the `true` value or the `false` value. |

In a `fmt` text:

- `{0}` is the value as it is: `true` or `false` for a `BOOL`.
- `{0, number}` groups the thousands with commas, as in `1,250`, for an `INT` or a `FLOAT`. A `FLOAT` shows at most 3
  decimals.
- `{{` and `}}` write a brace.

A `fmt` text with any other `{` form is `UI_FORMAT_INVALID`. `select` must be the last converter, and both its values
must be of the kind `prop` takes, such as two colours for `colour`:

```json
{
  "node": 1,
  "prop": "colour",
  "source": "ShowHint",
  "convert": [{"select": {"true": [0, 0, 0, 0.5], "false": [0, 0, 0, 0]}}]
}
```

A `ratio` gives 0 when the divisor is 0 or less.

## Routes

A route lists actions to run when something happens. For example, a button can send an event to your script.

```json
{"node": 7, "on": "clicked", "do": [{"do": "emit", "event": "PauseRequested"}]}
```

Pair `node` with `on`. Use `clicked` for a button, `value_changed` for a slider change, or `user_value_edited`
for a player's edit. For the controller's Start button, use `"action":"MENU"` in place of `node` and `on`.

The `do` list runs in order. `emit` names an event of the contract. A missing event gives `UI_UNKNOWN_EVENT`.
Use `show` for a screen, `push` for a modal, `hide` to hide an instance, `pop` to remove a menu, and `back` to
take the document's Back action. [Making Game Menus](game-menus.md) includes complete examples.

## Asset paths

An image, a font and an `ASSET` value name an asset by its path: a mount, `://`, then the path inside it, such as
`assets://ui/portrait.png` for the file `assets/ui/portrait.png` of your project, or
`engine://fonts/inter/inter.font.json` for a font that comes with the engine. A path with `\`, an empty part, `.` or
`..` is `UI_ASSET_PATH_INVALID`. A path no asset has is `UI_ASSET_NOT_FOUND`.

## When a document has a problem

The editor refuses to import a document with any problem, and the Console shows an error for the file that lists
every problem, in line order. Each problem names the file, the line, a code, where in the document it is, and what is
wrong:

```text
assets://ui/menu.ui.json:6: UI_ASSET_NOT_FOUND at '/root/children/0/image': no asset has the path 'assets://ui/missing.png'
```

The part in quotes after `at` is the place in the document: `/root/children/0/image` is the `image` member of the
root's first child. Fix the file and save it again; the editor imports it again.

| Code | Meaning |
|---|---|
| `UI_JSON_INVALID` | The file is not valid JSON. |
| `UI_SCHEMA` | A member is missing, unknown or of the wrong type, or a value is out of range. |
| `UI_UNSUPPORTED_VERSION` | `version` is newer than this engine reads. |
| `UI_NOT_YET_SUPPORTED` | The document uses part of the format that a later version of the engine supports. |
| `UI_ID_INVALID` | An id is not a whole number from 1 to one less than its next id. |
| `UI_DUPLICATE_ID` | Two elements, or two members, have one id. |
| `UI_NAME_INVALID` | A name breaks the rule in [Names](#names). |
| `UI_DUPLICATE_NAME` | One name is used twice. |
| `UI_MEMBER_RESERVED_NAME` | A member is named like the contract. |
| `UI_LAYOUT_INVALID` | A layout does not fit together ([UI elements](ui-elements.md#layout-problems)). |
| `UI_BIND_TARGET_INVALID` | A binding's `prop` is not one its element has. |
| `UI_DUPLICATE_BINDING` | Two bindings set the same `prop` of one element. |
| `UI_UNKNOWN_MEMBER` | A binding names a property the contract does not have. |
| `UI_UNKNOWN_NODE` | A binding or route names an element id the document does not have. |
| `UI_UNKNOWN_EVENT` | A route raises an event the contract does not have. |
| `UI_ROUTE_INVALID` | The chosen control cannot handle that trigger. |
| `UI_KIND_MISMATCH` | A converter, or a binding's result, is of the wrong kind. |
| `UI_FORMAT_INVALID` | A `fmt` text has a `{` form other than `{0}`, `{0, number}` or `{{`. |
| `UI_ASSET_PATH_INVALID` | An asset path is not a mount, `://` and a path. |
| `UI_ASSET_NOT_FOUND` | No asset has that path. |

A document that changes while the game plays reaches the game the next time you press Play.

## Stored And Playable Forms

A file can describe more than the game can run. For example, a document can name another widget with `use`.
The editor can find that path when you move an asset, even though importing the document reports
`UI_NOT_YET_SUPPORTED`. The same distinction matters for a repeat template, a drag preview, and spawning a
widget. For a playable menu, put the controls in the document itself.

When a document extends another, change inherited paths in the base file. Moving an asset updates local asset
references in the files that contain them. Text that happens to spell the same path stays text. The editor can
reimport the documents that depend on a changed base.

If you build Conjure from source, [Documents and registries](../handbook/engine/ui/guides/documents-and-registries.md)
explains how the engine reads these files.
<!-- doc-content:body:end -->
