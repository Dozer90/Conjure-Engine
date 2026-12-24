---
kind: header
---

[Engine](../../engine.md) → [Ui](../ui.md)

# draw_data.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/ui/draw_data.h` |
| C++ guides | [UI](guides/index.md), [Store and values](guides/store-and-values.md) |

<p>A context&#x27;s paint for one frame. <code>clear()</code> keeps capacity, so a context repainting each frame allocates nothing in a steady frame (22.2).</p>

## Structs

| File | Description |
|---|---|
| [`draw_command`](draw-data/draw-command.md) | One draw: a range of indices under one clip, texture or page, and material. Adjacent commands merge only when all of these match (13.1). |
| [`draw_data`](draw-data/draw-data.md) | A context&#x27;s paint for one frame. <code>clear()</code> keeps capacity, so a context repainting each frame allocates nothing in a steady frame (22.2). |
| [`draw_vertex`](draw-data/draw-vertex.md) | One vertex, 24 bytes, laid out as <code><a href="../renderer/ui-draw-list/ui-vertex.html">renderer::ui_vertex</a></code> so extraction copies whole arrays. |
| [`glyph_page_ref`](draw-data/glyph-page-ref.md) | The glyph page a text command samples: a page of a font document&#x27;s cooked payload, or a page of the <code>DYNAMIC</code> pool; and how it samples it. |
| [`text_effect`](draw-data/text-effect.md) | How an <code>SDF_TEXT</code> command turns distance into coverage. Outlines and shadows are appended by. |

## Enumerations

### `draw_material` {#symbol-draw-material}

```cpp
enum class draw_material : u8 {
    SOLID = 0,      // the vertex colour
    IMAGE,          // the vertex colour times the command's image
    SDF_TEXT,       // the vertex colour, its alpha times a signed distance field page's coverage
    COVERAGE_TEXT   // the vertex colour, its alpha times a one-channel coverage page (DYNAMIC text)
};
```

How a command colours what it covers, in <code><a href="../renderer/ui-draw-list.html#symbol-ui-material">renderer::ui_material</a></code>&#x27;s order.

### `glyph_page_ref::source` {#symbol-glyph-page-ref-source}

```cpp
enum class source : u8 {
    FONT_PAGE,      // a page of the font document 'font'
    DYNAMIC_POOL    // a page of the DYNAMIC pool
};
```

Where the page lives.

## Functions

### Public

#### `draw_vertex_params` {#function-draw-vertex-params}

<div class="function-declaration" id="function-draw-vertex-params-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a> draw_vertex_params(
    <a href="../core/types.html#symbol-u16">u16</a> effect,
    <a href="../core/types.html#symbol-u16">u16</a> occlusionSlotPlusOne = <span class="mi">0</span>) <span class="k">noexcept</span>;</code></pre></div>

<p>The bits of <code>draw_vertex::params</code>: the low 16, for <code>SDF_TEXT</code>, hold the index into <code>draw_data::effects</code> that the command&#x27;s effect also holds; the high 16 hold an occlusion slot + 1 (0: none), which this build always writes 0 (occlusion is a).</p>

#### `pack_display_colour` {#function-pack-display-colour}

<div class="function-declaration" id="function-pack-display-colour-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/types.html#symbol-u32">u32</a> pack_display_colour(
    <a href="../core/math/glm-types.html#symbol-vec4">math::vec4</a> linearColour) <span class="k">noexcept</span>;</code></pre></div>

<p>Packs a linear <code>COLOUR</code> value, clamped to [0, 1], into a <code><a href="draw-data/draw-vertex.html">draw_vertex</a></code> colour: each channel encoded once to display-referred sRGB (alpha stays linear), rounded to 8 bits, red in the low <code><a href="../core/types.html#symbol-byte">byte</a></code>.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
