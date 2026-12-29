[Engine](../../../engine.md) → [UI](../../ui.md) → [UI](index.md)

# Layout and paint
<!-- doc-template:guide -->

|---|---|
| Name | Layout and paint |
| Module | UI |
| `#include` | `conjure/ui/layout_axis.h` |
| Overview | [UI](../../ui.md) |

<!-- doc-content:purpose:start -->
How an instance's elements get their rectangles and become draw data, and how the pointer finds them again. The one
public piece is the axis arithmetic in `conjure/ui/layout_axis.h`; the rest is the runtime's step 4 inside the
module: the element tree (`engine/src/ui/elements/`), layout (`engine/src/ui/layout.h`), the three paint phases
(`engine/src/ui/paint.h`) and the hit list the next frame's pointer events are tested against
(`engine/src/ui/input_router.h`). Read it before changing how elements are placed, measured, drawn or hit.
<!-- doc-content:purpose:end -->

## Syntax

<!-- doc-content:syntax:start -->
```cpp
#include "conjure/ui/layout_axis.h"

using namespace conjure;
using namespace conjure::ui;

// The x axis of a 48-unit button 16 units in from its parent's right edge, its pivot on its own right edge.
axis_span place_pause_button(axis_span parent, f32 scale) {
    const axis_rule rule = {
      .mode = axis_mode::POINT, .size = axis_size::FIXED, .anchor = 1.0f, .position = -16.0f, .sizeValue = 48.0f
    };
    return arrange_axis(rule, parent, 1.0f, scale, 0.0f);   // parent {100, 1000} at scale 1 gives {1036, 48}
}
```
<!-- doc-content:syntax:end -->

## At a glance

<!-- doc-content:at_a_glance:start -->
| You want to... | Use |
|---|---|
| Place one axis of an element | `arrange_axis(rule, parent, pivot, scale, contentSize)` |
| Pin an element to a point of its parent | `axis_mode::POINT` with `anchor`, `position` and a `FIXED` or `FIT` size |
| Span a fraction of the parent | `axis_mode::STRETCH` with `anchor`, `anchorEnd` and the insets |
| Keep a size within limits | `sizeMin`, `sizeMax`, clamped about the pivot |
| Grow a bar from a value | a binding to the axis's anchor end (`layout.x.anchor.end`) through `ratio` |
<!-- doc-content:at_a_glance:end -->

## Variables and Properties

<!-- doc-content:variables:start -->
| Type | Fields |
|---|---|
| `axis_rule` | `mode` (`POINT`, `STRETCH`), `size` (`FIT`, `FIXED`; POINT only), `anchor`, `anchorEnd` (STRETCH), `position` (POINT), `insetStart`, `insetEnd` (STRETCH), `sizeValue` (FIXED), `sizeMin`, `sizeMax` |
| `axis_span` | `start` and `size` in surface pixels |
<!-- doc-content:variables:end -->

<!-- doc-content:body:start -->
## One axis at a time

Layout solves each axis of an element on its own, so `arrange_axis()` is a pure function of the axis's rule, the
parent's span, the element's pivot, the context's scale (surface pixels per reference unit) and the element's
measured content. Lengths in a rule are reference units; spans are surface pixels.

| Mode | Placement |
|---|---|
| `POINT` | the pivot sits at `anchor` (a fraction of the parent, clamped to 0 to 1) plus `position` times the scale; the size is `sizeValue` times the scale (`FIXED`) or the measured content (`FIT`), which is in pixels already |
| `STRETCH` | the element spans `anchor` to `anchorEnd` of the parent (the end clamped between the start and 1), less `insetStart` and `insetEnd` times the scale, inward positive |

Either way the size is clamped to `sizeMin` and `sizeMax` times the scale about the pivot, a maximum below the
minimum gives the minimum, and a size is never negative. Insets wider than the parent give 0 before the clamp, and a
`STRETCH` axis whose ends meet has no size and draws nothing. Stretching a bar across a 1280-pixel parent with
24-unit insets at scale 2/3 gives a start of 16 and a size of 1248.

## The element tree

Each instance has one element per program node in pre-order. Index 0 is the root. Bindings can change visibility,
opacity, colour, enabled state, label text and font, image, anchors, a split ratio, and slider value where the
node supports them. Each element has a rectangle and an instance-specific handle.

Writing a property marks what the change needs: a text, image or anchor-end change marks layout, any change marks
paint, and an equal value marks nothing. A colour change therefore only repaints. `visible` and `enabled` are
inherited: a hidden element hides its children, and a button inside a disabled button is disabled.

## Layout

`layout_frame_of` starts with the context's last non-empty layout surface. The document's aspect limits can
narrow or shorten the root frame, centred on that surface. `scale_in` uses this frame. The default `MATCH_MIN`
takes the smaller ratio to the reference size (initially 1920 by 1080). `MATCH_HEIGHT` takes only the height
ratio. `PHYSICAL` takes `contentScale`. The runtime supplies this information per tree.

For each axis `layout.cpp` measures from children to parents, then arranges from parents to children. Width
comes first. A panel can place a child by anchors, pivot, and insets. A container can allocate the child's
span instead. Hidden children take no space in the container's list. Padding reduces the available rectangle.
Child margins count towards their requests where supported. Split and scroll layouts ignore child margins.

- A `stack` distributes a row or column with `arrange_axis`. `FIXED` specifies length, `FIT` asks for content,
  and `FILL` shares space by weight subject to minima and maxima. The default weight is 1 and valid weights
  run from 0.000001 to 1,000,000. The gap separates neighbours. `justify` places spare space along the line
  and `alignItems` sets cross-axis alignment. `SPACE_BETWEEN` distributes surplus between neighbours.
- A `grid` places rows of cells. A `wrap` divides children into lines using the width already assigned.
  `overlay` fits children in the same box. `safe_area` accounts for surface insets. `split` divides the
  available span between two panes with a divider. A layout type alone does not imply interaction support.
  See [Stored Forms And Inheritance](documents-and-registries.md#stored-forms-and-inheritance).

`FIT` content is measured only when it is stale: its text or image changed, the scale changed, or a label's font
family is no longer the one it was measured with. What measuring reads:

| Element | Content |
|---|---|
| label | its text in its family at its size times the scale, a line for each line end: the widest line and the height of all; zero when it cannot be laid out |
| image | its texture's size times the scale, from the image metrics provider; zero with no image or no provider |
| panel, button | zero: give their axes a `FIXED` size or stretch them |

An image the provider does not know yet measures 0, and the tree asks again at the next layout. When a font family
finishes loading or reloads, or an image metrics provider is installed or replaced, a measure can be stale with no
property changed: the runtime's `invalidate_fonts()` and `invalidate_content()` then drop every measure and mark
layout. The providers are
described in [Running the game UI](running-game-ui.md#providers); font families and the tofu family in
[Laying out text](../../text/guides/laying-out-text.md), font assets in
[Fonts and import](../../text/guides/fonts-and-import.md).

## State Order

`painter::node_state::resolve` considers each authored property independently. In descending priority the
states are `disabled`, `pressed`, `selected`, `focused`, `hovered`, and `normal`. The highest active state
that **sets that property** wins regardless of JSON order. For example, a pressed opacity can coexist with
a selected fill. Bound colour or opacity wins for that channel. An ordinary exposed colour write changes the
underlying colour and leaves state overrides in play. An authored outline is used while focused.

The button control path includes sliders. It can get a press from the mouse or a held confirm, and focus
from the current players' stops. `set_state` changes selection independently. A complete click between paints
can therefore require a repaint even when the press has already ended. State changes alone need no new layout.

## The three paint phases

The runtime collects hits before painting when geometry or reach has changed. It resolves focus and control
states against those hits. It paints the presented layers from base to top, in tree order within each layer.
There are three phases.

1. **Look up.** Every shown label of every presented tree lays out its text and looks up its glyphs, before anything is
   drawn: those of a DYNAMIC family in the dynamic glyph pool, those of a RASTER or SDF family in the family's baked
   pages. One label can use both, since each glyph comes from the first font of the fallback chain that has it. Glyphs
   outside the clip are skipped, so a 64 KiB label costs only what it shows. A DYNAMIC glyph, and a
   RASTER one at a baked size, has its pen snapped: to a quarter pixel, which chooses the image, below the family's
   subpixel size, else to a whole pixel. A pixel font snaps to whole pixels at every size, and an SDF glyph or another
   scaled RASTER one stays where the pen is. A character no font has is glyph 0. It
   answers `TOFU`, as every character of the tofu family does, without asking the pool or the pages, so it draws the
   same box in every font. A label that is fully transparent or has no text looks up nothing.
2. **Rasterise.** The pool rasterises the frame's requests once, on the job system when the runtime has one, and
   each `REQUESTED` answer is replaced by the pool's result.
3. **Draw.** The elements are drawn:

| Element | Draws |
|---|---|
| panel, button, slider | Solids use the resolved fill and opacity. A slider maps its value onto the track in local coordinates. |
| image | one `IMAGE` quad of its texture in its tint, or a `SOLID` quad of the tint with no image |
| label | a `COVERAGE_TEXT` quad per glyph from the pool's pages or a RASTER family's, an `SDF_TEXT` quad from an SDF family's, with the edge gain of its scale as its effect; a glyph scaled by the lookup's `scale`, for a `FALLBACK` from the nearest cached size and for a glyph too large for a page; the tofu box (four `SOLID` quads) for a `TOFU` answer, and for a missing-character glyph without ink |

Each line of a label starts at its left edge. A label with a `FIT` width shows its whole text; any other width cuts each
line at the last glyph that fits. Labels do not wrap or shrink their text yet. Rectangles snap to whole pixels. The
snapped rectangle places a label's text, but the text is laid out in the label's own width, before snapping and in 64ths
of a pixel: snapping can take almost a pixel off, which would cut the last character of a text that fits, at some
positions only. A pixel font at a whole multiple of its baked size sets `glyph_page_ref::nearest`, so its page is
sampled nearest and its pixels stay sharp ([The baked pages](../../text/guides/fonts-and-import.md#the-baked-pages)). A
quad that is sampled in another way starts a new command. The draw writer appends four vertices and six indices per quad, drops quads with no area, and extends
the last command when a quad has the same material, texture, page, clip and text effect, so adjacent quads of one
material merge. A hidden element and its children draw nothing. An empty surface draws nothing and leaves nothing to
hit. The painter keeps its scratch buffers, so a steady frame allocates nothing.

> [!WARNING]
> The pool's `begin_frame()` belongs to the caller, once per frame before any context paints; the runtime calls it
> in step 4. A glyph the full pool turns away draws the tofu box, and one past the frame's rasterise budget draws
> scaled from a cached size: the runtime paints again next frame until every glyph is resident. See
> [The glyph pool](../../text/guides/glyph-pool.md) for the pool's answers and budgets.

## Text rasterised ahead

A screen's first frame would ask the pool for all its glyphs at once. So after paint the runtime queues the glyphs of
labels that do not show yet, and the pool rasterises them with the budget the frame left
([The glyph pool](../../text/guides/glyph-pool.md#rasterising-ahead)):

- when an instance is made, and when `invalidate_fonts()` runs, the glyphs of its labels. Of the screen that shows, only
  the hidden labels are queued, since its own paint rasterises the rest;
- when the scale changes, those of every instance at the new scale, once it has lasted ten frames: while a window's edge
  is dragged, every frame has another one;
- last, the prewarm lists of the labels' families.

A character no font of the label has is left out: the label draws the box in its place itself, not a glyph.

## The hit list

`painter::collect_hits` records each shown element's transformed bounds intersected with its clip. It keeps
the element handle and a separate target handle, so a label can address its enclosing button. Non-rectilinear
transforms and sliders also keep the local rectangle and inverse transform. `topmost_at` checks entries in
reverse order. The minimum edge belongs to the rectangle and the maximum edge to its neighbour.

For a stack, the supporting layer is the highest blocker, or the base when none blocks. The runtime drops hits
below it and drops entries without targets above it. Thus a non-blocking menu can pass a press through its
decoration. On the supporting layer an untargeted hit can still cover a target. The next input pump uses that
list. [Who Receives Input](running-game-ui.md#who-receives-input) describes context order.

A left press arms a target. A release over the same armed button clicks it and still reaches gameplay. Losing
the target, losing focus, or changing the stack top cancels the press. Empty surfaces give up pointer input.

### Dragging A Slider

`paint_slider` and `edit_slider` use the same `slider_track` with the tree's layout scale. By default the
square knob has the control's height, capped at a fifth of its width. The bar is a quarter as thick as
that square and runs between the knob's two extreme centre positions.

Either size property insets the bar by five reference units on each side, leaving two for the focus
ring and three clear. If the inset leaves no width or height, the default geometry applies.

- `knobWidth` gives the knob the inner height. Its width is capped at a fifth of the control's width
  and must fit inside the inset. The centre travels from half a knob width inside the left edge of
  the bar to the same distance inside the right edge. The bar keeps its original thickness unless
  `trackHeight` is set.
- `trackHeight` sets the bar's thickness up to the inner height. On its own it leaves the knob and
  travel unchanged. A centre outside the inset still splits the bar at the nearest end.
- `trackColour` supplies the unfilled side's linear RGBA. The painter packs the colour for display,
  or uses the default grey (`#3f4850`), then applies the resolved opacity. A state fill changes
  only the filled side. The white knob follows the same opacity.

`slide_pointer` calls `edit_slider`, which converts the pointer through the hit's inverse transform.
Pressing within the knob's horizontal span preserves the grab offset. Pressing elsewhere in the control
sets the value from that position. Movement continues to edit the pressed knob beyond its bounds,
clamping to the ends. Hover stays with that knob. Releasing over a neighbour cannot click it.

Back cancels the drag and keeps the edit. Player zero can also cancel a drag on a passive HUD. Another player
with the same navigation owner can cancel a drag there through Back. A new non-left mouse press during a drag
is consumed and ends it. Loss of focus or a switch to `DISABLED` also forgets the press.

### Cursor Mode

The host owns the cursor. `ui_subsystem` reports the window's current mode through `set_cursor_mode`.
`NORMAL`, `HIDDEN`, and `CAPTURED` can supply physical positions. In `DISABLED` the game has a virtual
pointer. The UI clears the inside flag, cancels presses, and ignores that virtual motion. Unlocking leaves
the position unknown until a move or cursor enter or leave report. A blocking layer still covers presses and
scrolling while locked or waiting. With no blocker there is no synthetic hit. See
[The Engine's Own Router](../../engine/guides/frame-layers-and-time.md#the-engines-own-router).

> [!WARNING]
> The hit list is the previous paint's: an element moved or shown in this frame's step 4 is hit from the next
> frame's step 1. Test pointer behaviour across a frame boundary, as `tests/ui/test_input_router.cpp` does.
<!-- doc-content:body:end -->

## Functions

<!-- doc-content:functions:start -->
| Function | Purpose |
|---|---|
| `axis_span arrange_axis(const axis_rule &rule, axis_span parent, f32 pivot, f32 scale, f32 contentSize)` | place one axis of an element in its parent's span; `noexcept` |
<!-- doc-content:functions:end -->

------------------------------------------

**See also:**

<!-- doc-content:related:start -->
- C++ guide: [Running the game UI](running-game-ui.md) for the frame step that runs layout and paint
- C++ guide: [Store and values](store-and-values.md) for the draw data paint writes
- C++ guide: [Documents and registries](documents-and-registries.md) for the node placements layout reads
- C++ guide: [The glyph pool](../../text/guides/glyph-pool.md) for the dynamic pool paint draws text from
- C++ guide: [Laying out text](../../text/guides/laying-out-text.md) for font families, line layout and the tofu family
- C++ guide: [Fonts and import](../../text/guides/fonts-and-import.md) for the font assets labels name
- 🛠 Handbook: [UI module](../../ui.md)
<!-- doc-content:related:end -->
