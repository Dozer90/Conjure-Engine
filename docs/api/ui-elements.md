[Create with Conjure](index.md)

# UI elements
<!-- doc-template:chapter -->

<!-- doc-content:purpose:start -->
A [UI document](ui-documents.md) holds a tree of elements. The root holds the rest of the screen. You can place
each child yourself or let a container arrange its children. This page covers the elements used in the score
display and [game menus](game-menus.md).

<!-- screenshot: ui-elements/score-hud: the Game panel while playing, showing the score display of the UI documents page (the dark root panel, the light backdrop strip, the yellow icon, "Score 1,250", the green bar a little over half full, "Playing" and the red button at the top right); a project with that document as assets/ui/hud.ui.json, registered as Hud, a script that sets Score to 1250 and MaxScore to 2000 and shows Hud, the scene saved, F5 pressed, Game tab clicked; Midnight theme, 100 % scale, window 1920x1080 -->
![The score display with its icon, text, and bar while the game plays](images/ui-elements/score-hud.jxl)
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
## Elements For Screens And Menus

| `type` | What it draws | Its own members |
|---|---|---|
| `panel` | A rectangle in its `colour`. It holds other elements. | `children` |
| `image` | A picture stretched over its rectangle, or, with no picture, a rectangle in its `colour`. | `image` |
| `label` | Text. | `text`, `font`, `size` |
| `button` | A control the player can click or confirm. | `children`, `enabled`, `states` |
| `stack` | Children in a row or column. | `axis`, `gap`, `alignItems`, `justify`, `children` |
| `slider` | A value along a horizontal track. | `min`, `max`, `value`, `step`, `keyStep`, `enabled`, `states` |

Every element has these members as well:

| Member | Required | What it holds | Default |
|---|---|---|---|
| `id` | yes | A whole number, unique among the document's elements ([Ids](ui-documents.md#ids)). | |
| `type` | yes | An element type such as `button`. | |
| `name` | no | A name for the element ([Names](ui-documents.md#names)). Agents use it to find the element. | none |
| `notes` | no | A string for you; the engine ignores it. | none |
| `layout` | no | Where the element sits and how big it is ([Layout](#layout)). | it fills its parent |
| `visible` | no | `false` hides the element and everything inside it. | `true` |
| `colour` | no | `[r, g, b, a]` in linear colour. A stack has none. | see each type |

### Panel

A panel is a box for other elements. Its `colour` defaults to `[0, 0, 0, 0]`, which draws nothing, so a panel without
a colour only arranges what is inside it.

### Image

```json
{"id": 2, "type": "image", "name": "Portrait", "image": "assets://ui/portrait.png"}
```

`image` is the [asset path](ui-documents.md#asset-paths) of a texture. The picture is stretched over the element's
rectangle and tinted by `colour`, which defaults to white `[1, 1, 1, 1]`: white leaves the picture as it is. With no
`image`, the element is a rectangle in its `colour`, as the score bar in the
[example document](ui-documents.md#a-whole-document) is.

### Label

```json
{"id": 2, "type": "label", "name": "HealthLabel", "text": "HP", "size": 24}
```

| Member | What it holds | Default |
|---|---|---|
| `text` | The text to show. Write `\n` in it to start a new line. | `""` |
| `font` | The asset path of a font, such as `"assets://fonts/ui.font.json"`. | the project's default font |
| `size` | The text's size in reference units ([Sizes on any screen](#sizes-on-any-screen)), above 0. | `16` |
| `colour` | The text's colour. | white, `[1, 1, 1, 1]` |

A label with no `font` uses the default font that the project's settings name. When there is none, its text draws
as boxes ([Text with no font](fonts.md#text-with-no-font)). [Fonts](fonts.md) explains fonts and how to add your
own.

Each `\n` in the text starts a new line, and the lines begin at the label's left edge. Text does not wrap by itself: if
the label's width is not `FIT` ([Size](#size)) and a line is wider, that line is cut after the last character that fits.
A label with no width, such as a `FIXED` width of 0 or a stretched axis whose `insets` meet or cross
([Stretched](#stretched)), draws no text.

### Button

```json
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
```

Put a label in the button's `children` to give it text. A light button shows its brightest shade and an inner
border on hover or focus, then darkens when pressed. Use `states` to change the `fill`, focus `outline` or
`opacity`, as in `"states":{"hovered":{"opacity":0.8}}`.

`enabled` (default `true`) set to `false` makes the button, and every button inside it, ignore clicks. A route says
what a click does ([Routes](ui-documents.md#routes)).

### Stack

Set `axis` to `ROW` or `COLUMN`. A stack places its children in order with a `gap` between them. Set a child's
size along the stack to `FIXED`, `FIT`, or `FILL`. Children with `FILL` share the space left over according to
their weights and size limits. [Arrange A Row Or Column](game-menus.md#arrange-a-row-or-column) shows how.

### Slider

`min` and `max` start at 0 and 1. Keep `max` above `min`. The starting `value` defaults to the minimum. Give
`step` a positive value to snap the slider or leave it at zero for a continuous drag. `keyStep` sets how far a
key or controller moves the value. It defaults to the larger of `step` and 5% of the range. A one-way binding
makes a slider display-only. For a volume control use a [two-way binding](ui-documents.md#bindings).

## Sizes On Any Screen

Lengths use reference units. With the [project defaults](project-settings.md#ui), the reference screen is
1920 by 1080. Multiply each length by the smaller of `width / 1920` and `height / 1080` to get its size in pixels.

| Window | Scale | A 64-unit button |
|---|---|---|
| 1920 by 1080 | 1 | 64 pixels |
| 1280 by 720 | 0.667 | about 43 pixels |
| 3840 by 2160 | 2 | 128 pixels |
| 2560 by 1080 | 1 | 64 pixels |

## Layout

For a panel or button, `layout` places each child inside its parent. The root uses the whole screen. The `x`
axis runs from left (0) to right (1), and `y` runs from top (0) to bottom (1).

```json
"layout": {
  "x": {"anchor": 0, "position": 120, "size": {"mode": "FIT"}},
  "y": {"anchor": 0, "position": 44},
  "pivot": [0, 0]
}
```

| Member | What it holds | Default |
|---|---|---|
| `x` | How the element is placed across. | it stretches across its whole parent |
| `y` | How the element is placed down. | it stretches down its whole parent |
| `pivot` | `[x, y]` from 0 to 1: the point of the element that its anchor places, `[0, 0]` its top-left corner and `[1, 1]` its bottom-right. | `[0.5, 0.5]`, its centre |

An axis is anchored in one of two ways, chosen by its `anchor`.

### At a point

A number from 0 to 1 anchors the axis at that point of the parent: 0 is its start, 0.5 its middle and 1 its end.
The element's pivot sits at that point, moved by `position` reference units (default 0). The size comes from `size`.

In the button above, `x` is anchored at 1 (the parent's right edge), moved 48 units left, and the pivot `[1, 0]`
puts the button's right edge there: the button sits 48 units in from the right.

### Stretched

A pair `[start, end]`, with `0 <= start < end <= 1`, stretches the axis from `start` to `end` of the parent.
`insets` (default `[0, 0]`) moves each end inward by that many reference units:

```json
"x": {"anchor": [0, 1], "insets": [24, 24]}
```

This element spans its parent's width, less 24 units on each side. A stretched axis has no `position`, and its size
comes from its parent, so its `size` takes only `min` and `max`.

A binding can move a stretched axis's end ([Bindings](ui-documents.md#bindings)): `layout.x.anchor.end` and
`layout.y.anchor.end` take a number from 0 to 1, which is how a bar fills. When the end reaches the start, the
element has no size and draws nothing.

### Size

On an axis anchored at a point, `size` sets the element's size:

| Member | What it holds |
|---|---|
| `mode` | `"FIXED"`: the size is `value`. `"FIT"` (the default): the size of the element's content. |
| `value` | The size in reference units, 0 or more. Only with `"FIXED"`, which needs it. |
| `min` | The smallest size, 0 or more. |
| `max` | The largest size, 0 or more. |

`FIT` measures the content: for a label, its widest line and the height of all its lines at its `size`; for an image,
its picture at its own size, scaled ([Sizes on any screen](#sizes-on-any-screen)). A panel, a button, or a stack takes
the room its children need. With no children it measures 0, as a slider and an image with no picture do.

`min` and `max` apply to both kinds of axis. The element grows or shrinks about its pivot.

> [!IMPORTANT]
> In a panel, give a button a `FIXED` size or stretch it on each axis where its content would measure zero.
> In a stack you can also let it grow.

### Layout problems

These layouts are refused with `UI_LAYOUT_INVALID` when the document is imported
([When a document has a problem](ui-documents.md#when-a-document-has-a-problem)):

- an `anchor` number outside 0 to 1, or a pair that is not `0 <= start < end <= 1`
- `insets` on an axis anchored at a point, or `position` on a stretched axis
- `mode` on a stretched axis, or `"FILL"` on an anchored axis
- `value` without `"FIXED"`
- a negative size, or `min` above `max`
- a `pivot` outside 0 to 1

On an anchored layout, supplying an axis without its `anchor`, or `"FIXED"` without `value`, gives `UI_SCHEMA`.

## Drawing order

Elements are drawn in the order the document lists them: a parent before its children, and each child before the
children listed after it. What comes later is drawn on top. In the example document, the root panel is drawn first,
then the backdrop over it, then the icon, the labels, the bar and the button.

`visible: false` hides an element and everything inside it, whatever their own `visible` says.

## Clicking a button

The player can [choose a focused button](game-menus.md#move-the-focus) or click with the left mouse button.
A click has two parts:

1. The player presses the left button over a shown, enabled button. The press belongs to the button.
2. The player releases the left button. If the pointer is still over that button, it is a click: the button's route
   runs, and your script's handler runs in the same frame
   ([Showing a screen and handling a button](showing-a-screen.md)).

The element drawn on top under the pointer decides what a press does:

- A label or other element inside a button counts as the button, so a press on a button's text presses the button.
- Any element drawn over a button, other than one inside it, blocks it, even a panel with no colour.
- An element with no size cannot be pressed.

A button that is hidden or disabled while pressed forgets the press, and the release does nothing.

### Clicks and your game's input

The UI can take a press on a button or slider. A blocking menu also takes presses and scrolling over empty space.
Releases and movement still reach the game. `UI.CapturesPointer` covers an interactive target, a slider drag,
or a blocking layer under the pointer. Check it before handling the mouse yourself.

```csharp
if (!UI.CapturesPointer)
{
    // Check for a press in the game world here.
}
```

If you build Conjure from source, [Layout and paint](../handbook/engine/ui/guides/layout-and-paint.md) explains how
the engine places and draws elements.
<!-- doc-content:body:end -->
