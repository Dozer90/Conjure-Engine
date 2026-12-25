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

Each instance has an element tree with one element per node of its program, in the program's pre-order (index 0 is
the root). An element holds the properties bindings write (`visible`, `enabled`, `colour`, a label's text, an image,
the anchor end of a stretched axis) and the rectangle layout gave it. Its handle is its node index with generation 1,
and a handle from another instance fails with `ELEMENT_NOT_ALIVE`.

Writing a property marks what the change needs: a text, image or anchor-end change marks layout, any change marks
paint, and an equal value marks nothing. A colour change therefore only repaints. `visible` and `enabled` are
inherited: a hidden element hides its children, and a button inside a disabled button is disabled.

## Layout

Layout places the root in the context's layout surface and every other element in its parent's rectangle, one axis
at a time. It runs for a tree only when something needs it: a change marked layout, the surface or the scale moved
since the last layout, or a `FIT` image is still waiting for its size. A steady tree is not laid out at all.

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

> [!NOTE]
> The context's scale is `MATCH_MIN`: the smaller of the layout surface's two ratios to the 1920 x 1080 reference.
> While the surface is empty, layout keeps the last non-empty one, so nothing moves when the picture returns at the
> same size.

## The three paint phases

Paint draws the context's shown instances, in presentation order and in tree order within each, into the context's
`draw_data`, and rebuilds the hit list. A frame of text is complete: a glyph asked for this frame is drawn this
frame. Paint does that in three phases.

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
| panel, button | one `SOLID` quad of its colour; nothing when the colour is fully transparent |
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

Paint adds every shown element with a non-empty rectangle to the context's hit list, in paint order. An entry holds
the element's pixel rectangle, its element handle and its target: the button a press on it runs (a label on a button
runs the button), or none. `topmost_at(point)` tests the entries topmost first, so the element drawn last wins: a
panel over a button blocks it, and a later instance covers an earlier one.

The next frame's step 1 tests pointer events against this list, positions in surface pixels:

| Event | Effect |
|---|---|
| pointer move | the pointer's position; the pointer is captured while over an element whose target takes the pointer |
| left press | over a target that takes the pointer (a shown, enabled button), arms it and is consumed; otherwise it passes through |
| left release | over the armed button, its click, which runs the button's routes; never consumed, so no button stays down in the input snapshot |
| focus lost | forgets the armed press |
| cursor enter or leave | whether the pointer is inside the surface; while it is outside, nothing is under it, so a press arms nothing and a release clicks nothing |

After paint rebuilds the list, a press whose button no longer takes the pointer (hidden, disabled or gone) is
forgotten, so its release clicks nothing even if the button is back by then.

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
