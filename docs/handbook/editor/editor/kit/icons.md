---
kind: header
---

[Editor](../../../editor.md) → [Widget Kit](../../widget-kit.md)

# icons.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/kit/icons.h` |
| API ↗ | [The editor](../../../../api/editor/index.md), [The widget kit](../../../../api/editor/widget-kit.md) |

<p>The kit&#x27;s icons: vector icons in a strict SVG subset, parsed once, flattened once per pixel size into a mesh and copied into a draw list with an offset and a colour.</p>

## Structs

| File | Description |
|---|---|
| [`kit::icon_command`](icons/kit-icon-command.md) |  |
| [`kit::icon_definition`](icons/kit-icon-definition.md) | A parsed icon: its <code>viewBox</code> and its shapes in document order. |
| [`kit::icon_element`](icons/kit-icon-element.md) | One drawn shape with its resolved style: the fill first, then the stroke, as SVG paints them. |
| [`kit::icon_paint`](icons/kit-icon-paint.md) |  |
| [`kit::icon_parse_result`](icons/kit-icon-parse-result.md) | What <code>parse_icon_svg</code> read and every problem found; the icon is usable only without problems. |
| [`kit::icon_problem`](icons/kit-icon-problem.md) | One thing wrong with an icon file: the path of the element or attribute it concerns and why. |
| [`kit::icon_registry::entry`](icons/kit-icon-registry-entry.md) |  |

## Classes

| File | Description |
|---|---|
| [`kit::icon_registry`](icons/kit-icon-registry.md) | The icons by name and their meshes. <code><a href="kit-context/kit-kit-context.html">kit_context</a></code> owns one with the built-ins registered. |

## Enumerations

### `kit::icon_command_kind` {#symbol-kit-icon-command-kind}

```cpp
enum class icon_command_kind : u8 {
    MOVE = 0,
    LINE,
    CUBIC,
    CLOSE
};
```

One step of a path in absolute <code>viewBox</code> units: <code>MOVE</code> and <code>LINE</code> use points[0]; <code>CUBIC</code> uses points[0] and points[1] as control points and points[2] as its end; <code>CLOSE</code> uses none.

### `kit::icon_fill_rule` {#symbol-kit-icon-fill-rule}

```cpp
enum class icon_fill_rule : u8 {
    NONZERO = 0,
    EVENODD
};
```

How a filled shape&#x27;s subpaths decide what is inside: <code>NONZERO</code> (SVG&#x27;s initial value) fills where the outlines wind around a point any number of times other than zero, <code>EVENODD</code> where they cross an odd number of times.

### `kit::icon_line_cap` {#symbol-kit-icon-line-cap}

```cpp
enum class icon_line_cap : u8 {
    BUTT = 0,
    ROUND,
    SQUARE
};
```

### `kit::icon_line_join` {#symbol-kit-icon-line-join}

```cpp
enum class icon_line_join : u8 {
    MITER = 0,
    ROUND,
    BEVEL
};
```

### `kit::icon_paint_kind` {#symbol-kit-icon-paint-kind}

```cpp
enum class icon_paint_kind : u8 {
    NONE = 0,
    CURRENT_COLOUR,         // the colour the caller draws the icon in
    TOKEN,                  // a colour token, var(--name)
    LITERAL                 // a fixed "#rrggbb"
};
```

What a fill or stroke is painted with.

### `kit::icon_tint` {#symbol-kit-icon-tint}

```cpp
enum class icon_tint : u8 {
    OWN = 0,                // currentColor takes the caller's colour; tokens and literals keep their own
    CALLER                  // every paint takes the caller's colour (a disabled widget's DISABLED_TEXT content)
};
```

Which colours a draw gives an icon&#x27;s paints.

## Forward Declarations

### `ImDrawList` {#symbol-imdrawlist}

```cpp
struct ImDrawList;
```

### `kit::icon_mesh_cache` {#symbol-kit-icon-mesh-cache}

```cpp
struct icon_mesh_cache;
```

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-kit::ICON_FLATTEN_TOLERANCE"></a><code>kit::ICON_FLATTEN_TOLERANCE</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">0.25</span>f</code> | The flattening tolerance in pixels: a curve is cut into chords that stay this close to it. A cubic gets at most 64 chords, which keeps the bound for any cubic whose control points lie inside the <code>viewBox</code> at sizes up to about 480 px; a larger or wilder curve strays further. A disc (a round cap or join) is a regular polygon whose sides stay this close to its circle, with at least 12 sides however small it is, and a radius of at least half a pixel (ImGui strokes a thinner line one pixel wide). |
| <a id="variable-kit::ICON_MAX_ATTRIBUTES"></a><code>kit::ICON_MAX_ATTRIBUTES</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-usize">usize</a></code> | <code class="signature"><span class="mi">64</span></code> | The most attributes one tag may carry. |
| <a id="variable-kit::ICON_MAX_COMMANDS"></a><code>kit::ICON_MAX_COMMANDS</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-usize">usize</a></code> | <code class="signature"><span class="mi">4096</span></code> | The most path commands an icon may hold, over all its shapes. |
| <a id="variable-kit::ICON_MAX_DASHES"></a><code>kit::ICON_MAX_DASHES</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-usize">usize</a></code> | <code class="signature"><span class="mi">1024</span></code> | The most dashes one subpath is cut into; a pattern that fine cannot be seen, so the subpath is stroked solid. |
| <a id="variable-kit::ICON_MAX_ELEMENTS"></a><code>kit::ICON_MAX_ELEMENTS</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-usize">usize</a></code> | <code class="signature"><span class="mi">1024</span></code> | The most elements a file may hold (the root excluded). |
| <a id="variable-kit::ICON_MAX_GROUP_DEPTH"></a><code>kit::ICON_MAX_GROUP_DEPTH</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-usize">usize</a></code> | <code class="signature"><span class="mi">32</span></code> | The deepest nesting of g elements a file may have. |
| <a id="variable-kit::ICON_MAX_MESH_POINTS"></a><code>kit::ICON_MAX_MESH_POINTS</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-usize">usize</a></code> | <code class="signature"><span class="mi">4096</span></code> | The most points an icon&#x27;s flattened outlines may have at one pixel size; beyond it the icon is refused at that size (a crossed box in the error token and one <code>WARN</code>). |
| <a id="variable-kit::ICON_MAX_MESH_VERTICES"></a><code>kit::ICON_MAX_MESH_VERTICES</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-usize">usize</a></code> | <code class="signature"><span class="mi">32768</span></code> | The most vertices an icon&#x27;s mesh may have at one pixel size, half of what 16-bit indices reach; beyond it the icon is refused at that size (a crossed box in the error token and one <code>WARN</code>). |
| <a id="variable-kit::ICON_MAX_PIXEL_SIZE"></a><code>kit::ICON_MAX_PIXEL_SIZE</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">1024.0</span>f</code> | The largest pixel size an icon is drawn at; a larger one draws nothing. |
| <a id="variable-kit::ICON_VIEW_BOX_MAX_EXTENT"></a><code>kit::ICON_VIEW_BOX_MAX_EXTENT</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">1.0</span>e6f</code> | The largest width or height of a <code>viewBox</code>, and the furthest its corner may lie from the origin, in its units. |
| <a id="variable-kit::ICON_VIEW_BOX_MIN_SIZE"></a><code>kit::ICON_VIEW_BOX_MIN_SIZE</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">1.0</span>e-<span class="mi">3</span>f</code> | The smallest width or height of a <code>viewBox</code>, in its units. |

## Functions

### Public

#### `kit::builtin_icon_names` {#function-kit-builtin-icon-names}

<div class="function-declaration" id="function-kit-builtin-icon-names-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::span&lt;<span class="k">const</span> std::string_view&gt; builtin_icon_names() <span class="k">noexcept</span>;</code></pre></div>

<p>The built-in icons&#x27; names, embedded at build time from engine/src/editor/kit/icons/&lt;name&gt;.svg.</p>

#### `kit::parse_icon_svg` {#function-kit-parse-icon-svg}

<div class="function-declaration" id="function-kit-parse-icon-svg-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="icons/kit-icon-parse-result.html">icon_parse_result</a> parse_icon_svg(std::string_view text);</code></pre></div>

<p>Parses an icon file in the subset of the header comment, reporting every problem by path rather than stopping at the first (a malformed tag ends the scan, since nothing after it can be placed).</p>

#### `kit::to_string` {#function-kit-to-string}

<div class="function-declaration" id="function-kit-to-string-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string to_string(<span class="k">const</span> <a href="icons/kit-icon-problem.html">icon_problem</a> &amp;problem);</code></pre></div>

<p>&quot;path: message&quot;, or the message alone for the document.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
