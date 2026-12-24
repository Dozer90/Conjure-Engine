---
kind: header
---

[Editor](../../../editor.md) → [Widget Kit](../../widget-kit.md)

# paint.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/kit/paint.h` |
| C++ guides | [The editor](../guides/index.md), [The widget kit](../guides/widget-kit.md) |

<p>Painting with tokens: the painter every kit widget and every module widget draws through, and the text metrics their <code>measure()</code> functions take.</p>



## Classes

| File | Description |
|---|---|
| [`kit::clip_scope`](paint/kit-clip-scope.md) | Narrows what a painter&#x27;s draw list shows to a rectangle (snapped) for its lifetime, intersected with the clip rectangle it had: the overlays of a picture that reach past its edge (a selection outline, a camera frame) end there instead of running over the strip above it. Only drawing is clipped, never ImGui&#x27;s hit testing: the widgets submitted meanwhile keep their window&#x27;s clip for the hover. A painter that draws nothing pushes nothing. Cannot be copied or moved. |
| [`kit::fixed_text_metrics`](paint/kit-fixed-text-metrics.md) | Deterministic metrics for tests and headless layout: every character (UTF-8 code point) advances the role&#x27;s size times <code>emAdvance</code>, the line height is the role&#x27;s (or its size times 1.25 when it has none, rounded to whole pixels), all times <code>scale</code>. |
| [`kit::painter`](paint/kit-painter.md) | Draws with tokens into one draw list. Cheap to make and copy: one per widget draw. |
| [`kit::text_metrics`](paint/kit-text-metrics.md) | How big a text is in a type role: the interface every <code>measure()</code> takes. |

## Enumerations

### `kit::corner_flags` {#symbol-kit-corner-flags}

```cpp
enum class corner_flags : u8 {
    NONE = 0,
    TOP_LEFT = 1 << 0,
    TOP_RIGHT = 1 << 1,
    BOTTOM_LEFT = 1 << 2,
    BOTTOM_RIGHT = 1 << 3,
    LEFT = TOP_LEFT | BOTTOM_LEFT,
    RIGHT = TOP_RIGHT | BOTTOM_RIGHT,
    TOP = TOP_LEFT | TOP_RIGHT,
    BOTTOM = BOTTOM_LEFT | BOTTOM_RIGHT,
    ALL = LEFT | RIGHT
};
```

Which corners of a rectangle are rounded (an axis tag rounds its outer side only).

### `kit::icon_turn` {#symbol-kit-icon-turn}

```cpp
enum class icon_turn : u8 {
    NONE = 0,
    QUARTER,
    HALF
};
```

How an icon is turned about its centre: <code>NONE</code> as drawn, <code>QUARTER</code> a quarter turn that points a downward icon right (<code>chevron.down</code> rotated -90 degrees: a collapsed section or group), <code>HALF</code> a half turn that points it up (an open dropdown&#x27;s chevron).

### `kit::text_align` {#symbol-kit-text-align}

```cpp
enum class text_align : u8 {
    LEFT = 0,
    CENTRE,
    RIGHT
};
```

Where <code>text_in</code> places a text along its rectangle.

### `kit::text_cut` {#symbol-kit-text-cut}

```cpp
enum class text_cut : u8 {
    CHARACTERS = 0,
    WORDS
};
```

Where <code>text_in</code> ends a text it cuts, before the ellipsis: after the last character that fits, or after the last whole word that does (a property&#x27;s label: &quot;Max fixed steps...&quot;), inside a word only where not even the first one fits.

## Forward Declarations

### `ImDrawList` {#symbol-imdrawlist}

```cpp
struct ImDrawList;
```

### `kit::kit_context` {#symbol-kit-kit-context}

```cpp
class kit_context;
```

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-kit::RADIAL_FILL_SEGMENTS"></a><code>kit::RADIAL_FILL_SEGMENTS</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">32</span></code> | How many segments approximate the ellipses of a radial fill (a fan in the middle, one ring per stop). |
| <a id="variable-kit::SHADOW_LAYERS"></a><code>kit::SHADOW_LAYERS</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-i32">i32</a></code> | <code class="signature"><span class="mi">4</span></code> | How many widening rounded rectangles a shadow is drawn with (<code>painter::shadow</code>), each at this share of <code>SHADE</code>&#x27;s opacity, so it is deepest at the edge and fades over its size. |

## Macros

### `kit::CONJURE_ENUM_FLAGS` {#symbol-kit-conjure-enum-flags}

```cpp
CONJURE_ENUM_FLAGS(corner_flags)
```

## Functions

### Public

#### `kit::count_code_points` {#function-kit-count-code-points}

<div class="function-declaration" id="function-kit-count-code-points-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/types.html#symbol-usize">usize</a> count_code_points(std::string_view text) <span class="k">noexcept</span>;</code></pre></div>

<p>The number of UTF-8 code points in a text: every <code><a href="../../../engine/core/types.html#symbol-byte">byte</a></code> that is not a continuation <code><a href="../../../engine/core/types.html#symbol-byte">byte</a></code> (10xxxxxx) starts one. Continuation bytes join the code point before them, so a stray one counts as nothing and a lead <code><a href="../../../engine/core/types.html#symbol-byte">byte</a></code> without its continuations as one.</p>

#### `kit::cuts_text` {#function-kit-cuts-text}

<div class="function-declaration" id="function-kit-cuts-text-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> cuts_text(<a href="../../../engine/core/types.html#symbol-f32">f32</a> textWidth, <a href="../../../engine/core/types.html#symbol-f32">f32</a> width) <span class="k">noexcept</span>;</code></pre></div>

<p>True when <code>painter::text_in</code> cuts a text <code>textWidth</code> wide in a rectangle <code>width</code> wide: the rectangle has no width, or the text is wider than it by more than the rounding of a rectangle measured for it. Pure.</p>

#### `kit::measure_text` {#function-kit-measure-text}

<div class="function-declaration" id="function-kit-measure-text-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> measure_text(<a href="tokens.html#symbol-kit-type-role">type_role</a> role, std::string_view text);</code></pre></div>

<p>A text measured with the current kit context&#x27;s metrics; zero without a current context.</p>

#### `kit::paint_theme_fill` {#function-kit-paint-theme-fill}

<div class="function-declaration" id="function-kit-paint-theme-fill-1"><pre><code><span class="na">CONJURE_API</span> <a href="../../../engine/core/types.html#symbol-u32">u32</a> paint_theme_fill(<a href="paint.html">ImDrawList</a> &amp;drawList, <span class="k">const</span> <a href="layout/kit-rect.html">rect</a> &amp;area, <span class="k">const</span> <a href="../theme/theme-fill.html">theme_fill</a> &amp;fill);</code></pre></div>

<p>Fills a rectangle with a theme fill in a draw list and returns the vertices written. <code>FLAT</code> is one rectangle. <code>LINEAR</code> follows CSS: the gradient line runs through the centre at <code>fill.angle</code> (0 upwards, 90 to the right, 180 downwards) and is long enough that the two corners it meets first and last take exactly the first and the last stop; the rectangle is cut into one convex band per stretch between stops (and before the first and after the last stop, where the end colours hold), each coloured per vertex, so any angle is exact with at most six vertices a band. <code>RADIAL</code> is an ellipse at <code>fill.centre</code> (fractions of the rectangle) through the farthest corner, as CSS&#x27;s farthest-corner ellipse: a fan for the middle and a ring of <code>RADIAL_FILL_SEGMENTS</code> segments per stop, clipped to the rectangle. A fill without stops, or with one, is drawn flat in <code>fill.colour</code> or that stop&#x27;s colour. Nothing (0) for an empty rectangle. Gradients interpolate in sRGB, as the theme file means them.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
