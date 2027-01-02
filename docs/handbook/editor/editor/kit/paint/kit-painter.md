---
kind: class
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [paint.h](../paint.md)

# kit::painter
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/paint.h` |
| Source File Path | `engine/src/editor/kit/paint.cpp` |
| C++ guides | [The editor](../../guides/index.md), [The widget kit](../../guides/widget-kit.md) |

## Syntax

```cpp
class CONJURE_API painter final
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">painter(
    <a href="../paint.html">ImDrawList</a> &amp;drawList,
    <a href="../kit-context/kit-kit-context.html">kit_context</a> &amp;kit,
    <a href="../../../../engine/core/types.html#symbol-u32">u32</a> recordItem = NO_RECORD_ITEM) <span class="k">noexcept</span>;</code></td><td>A painter over a draw list with a kit context&#x27;s tokens, typography and icons; texts are recorded to the frame record&#x27;s item <code>recordItem</code> (<code>NO_RECORD_ITEM</code>: none).</td></tr>
<tr><td>private</td><td><code class="signature">painter() <span class="k">noexcept</span>;</code></td><td></td></tr>
</tbody>
</table>



## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mDrawList</code></td><td><code class="signature"><a href="../paint.html">ImDrawList</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mKit</code></td><td><code class="signature"><a href="../kit-context/kit-kit-context.html">kit_context</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRecordItem</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature">NO_RECORD_ITEM</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `circle` {#function-circle}

<div class="function-declaration" id="function-circle-1"><pre><code><span class="k">void</span> circle(
    <span class="k">const</span> <a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;centre,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> diameter,
    <a href="../tokens.html#symbol-kit-colour-token">colour_token</a> colour,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> thickness = <span class="mi">0.0</span>f) <span class="k">const</span>;</code></pre></div>

<p>A circle&#x27;s outline drawn inside the disc <code><a href="#function-dot-1">dot</a>()</code> fills for the same centre and diameter: <code>thickness</code> pixels (0: <code>LINE_WIDTH</code>) wide, so a ring drawn over a dot edges it exactly (a hovered ball of the Scene view&#x27;s view-axes disc). Nothing for a diameter at or below the thickness, or one that is not finite.</p>

#### `dashed` {#function-dashed}

<div class="function-declaration" id="function-dashed-1"><pre><code><span class="k">void</span> dashed(
    <span class="k">const</span> <a href="../layout/kit-rect.html">rect</a> &amp;area,
    <a href="../tokens.html#symbol-kit-colour-token">colour_token</a> colour,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> dash,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> gap,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> thickness = <span class="mi">0.0</span>f,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> radius = <span class="mi">0.0</span>f) <span class="k">const</span>;</code></pre></div>

<p>A dashed outline drawn inside the rectangle (snapped): dashes of <code>dash</code> pixels with gaps of <code>gap</code> (each scaled by nothing: pass metric values), <code>thickness</code> pixels (0: <code>LINE_WIDTH</code>). With a <code>radius</code> the corners are solid quarter arcs and the dashes run along the straight edges between them, each edge&#x27;s pattern starting after its arc; without one the corners are square. A dash is at least one pixel and neither a dash nor a gap is longer than the rectangle; only the dashes inside the draw list&#x27;s clip rectangle are written.</p>

#### `dashed_line` {#function-dashed-line}

<div class="function-declaration" id="function-dashed-line-1"><pre><code><span class="k">void</span> dashed_line(
    <span class="k">const</span> <a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;from,
    <span class="k">const</span> <a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;to,
    <a href="../tokens.html#symbol-kit-colour-token">colour_token</a> colour,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> dash,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> gap,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> thickness = <span class="mi">0.0</span>f,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> phase = <span class="mi">0.0</span>f) <span class="k">const</span>;</code></pre></div>

<p>A dashed line from <code>from</code> to <code>to</code>, <code>thickness</code> pixels (0: <code>LINE_WIDTH</code>): dashes of <code>dash</code> pixels with gaps of <code>gap</code> (pass metric values), the first dash starting at <code>from</code> (an outline whose corners a projection turned, such as a camera&#x27;s frame in the Scene view). A horizontal or vertical line is filled as snapped rectangles, as <code><a href="#function-line-1">line</a>()</code> fills it, so it is crisp; any other is stroked dash by dash. A dash is at least one pixel and neither a dash nor a gap is longer than the line; only the dashes inside the draw list&#x27;s clip rectangle are written, at most 32768. Nothing for a line without length or a coordinate that is not finite. With a <code>phase</code> the pattern starts that many pixels before <code>from</code> (a dash in its first <code>dash</code> pixels, then a gap) and its dashes and gaps keep their length however short the line: an outline drawn line by line passes on the length it has drawn so far, so its dashes run on across its joins, where each short line would start with a dash and read solid.</p>

#### `dot` {#function-dot}

<div class="function-declaration" id="function-dot-1"><pre><code><span class="k">void</span> dot(
    <span class="k">const</span> <a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;centre,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> diameter,
    <a href="../tokens.html#symbol-kit-colour-token">colour_token</a> colour) <span class="k">const</span>;</code></pre></div>

<p>A filled circle of <code>diameter</code> whose bounding square starts at the whole pixel nearest to <code>centre</code> less half the diameter.</p>

<div class="function-declaration" id="function-dot-2"><pre><code><span class="k">void</span> dot(
    <span class="k">const</span> <a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;centre,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> diameter,
    <span class="k">const</span> <a href="../../theme/theme-colour.html">theme_colour</a> &amp;colour) <span class="k">const</span>;</code></pre></div>

<p><code><a href="#function-dot-1">dot</a>()</code> in a literal colour, for one that is data: a light&#x27;s own colour on its handles.</p>

#### `draw_list` {#function-draw-list}

<div class="function-declaration" id="function-draw-list-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../paint.html">ImDrawList</a> *draw_list() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The draw list it paints into; <code>nullptr</code> for a painter that draws nothing.</p>

#### `fill` {#function-fill}

<div class="function-declaration" id="function-fill-1"><pre><code><span class="k">void</span> fill(
    <span class="k">const</span> <a href="../layout/kit-rect.html">rect</a> &amp;area,
    <a href="../tokens.html#symbol-kit-colour-token">colour_token</a> colour,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> radius = <span class="mi">0.0</span>f,
    <a href="../paint.html#symbol-kit-corner-flags">corner_flags</a> corners = corner_flags::ALL) <span class="k">const</span>;</code></pre></div>

<p>Fills a rectangle (snapped) in a token, optionally rounded at <code>corners</code>.</p>

<div class="function-declaration" id="function-fill-2"><pre><code><a href="../../../../engine/core/types.html#symbol-u32">u32</a> fill(
    <span class="k">const</span> <a href="../layout/kit-rect.html">rect</a> &amp;area,
    <a href="../tokens.html#symbol-kit-fill-token">fill_token</a> chrome) <span class="k">const</span>;</code></pre></div>

<p>Fills a rectangle (snapped) with a chrome fill: flat, linear or radial (<code><a href="../../theme/theme-fill.html">theme_fill</a></code>&#x27;s rules). Returns the vertices written.</p>

#### `fill_colour` {#function-fill-colour}

<div class="function-declaration" id="function-fill-colour-1"><pre><code><span class="k">void</span> fill_colour(
    <span class="k">const</span> <a href="../layout/kit-rect.html">rect</a> &amp;area,
    <span class="k">const</span> <a href="../../theme/theme-colour.html">theme_colour</a> &amp;colour,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> radius = <span class="mi">0.0</span>f,
    <a href="../paint.html#symbol-kit-corner-flags">corner_flags</a> corners = corner_flags::ALL) <span class="k">const</span>;</code></pre></div>

<p>Fills a rectangle (snapped) in a literal colour: values that are data, such as a colour swatch.</p>

#### `fill_gradient` {#function-fill-gradient}

<div class="function-declaration" id="function-fill-gradient-1"><pre><code><span class="k">void</span> fill_gradient(
    <span class="k">const</span> <a href="../layout/kit-rect.html">rect</a> &amp;area,
    <span class="k">const</span> <a href="../../theme/theme-colour.html">theme_colour</a> &amp;topLeft,
    <span class="k">const</span> <a href="../../theme/theme-colour.html">theme_colour</a> &amp;topRight,
    <span class="k">const</span> <a href="../../theme/theme-colour.html">theme_colour</a> &amp;bottomRight,
    <span class="k">const</span> <a href="../../theme/theme-colour.html">theme_colour</a> &amp;bottomLeft) <span class="k">const</span>;</code></pre></div>

<p>Fills a rectangle (snapped) with literal colours at its four corners, mixed across it (values that are data: a colour picker&#x27;s saturation and value area, its hue and alpha strips, a gradient&#x27;s bar). Square corners.</p>

#### `icon` {#function-icon}

<div class="function-declaration" id="function-icon-1"><pre><code><span class="k">void</span> icon(
    std::string_view name,
    <span class="k">const</span> <a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;position,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> pixelSize,
    <a href="../tokens.html#symbol-kit-colour-token">colour_token</a> colour) <span class="k">const</span>;</code></pre></div>

<p>An icon of the kit context&#x27;s registry as a square of <code>pixelSize</code> at <code>position</code> (rounded); currentColor becomes the token&#x27;s colour. Inside a disabled scope every paint becomes it, token and literal paints included, so the icon is wholly in the token the caller passes (the kit&#x27;s widgets pass <code>DISABLED_TEXT</code> there). A missing icon draws a crossed box in the error token (one <code>WARN</code> per name).</p>

<div class="function-declaration" id="function-icon-2"><pre><code><span class="k">void</span> icon(
    std::string_view name,
    <span class="k">const</span> <a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;position,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> pixelSize,
    <a href="../tokens.html#symbol-kit-colour-token">colour_token</a> colour,
    <a href="../paint.html#symbol-kit-icon-turn">icon_turn</a> turn) <span class="k">const</span>;</code></pre></div>

<p>An icon as <code><a href="#function-icon-1">icon</a>()</code> draws it, turned about the centre of its square.</p>

#### `image` {#function-image}

<div class="function-declaration" id="function-image-1"><pre><code><span class="k">void</span> image(
    <a href="../../../../engine/core/types.html#symbol-u64">u64</a> texture,
    <span class="k">const</span> <a href="../layout/kit-rect.html">rect</a> &amp;area,
    <span class="k">const</span> <a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;uvMin = <a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a>(<span class="mi">0.0</span>f, <span class="mi">0.0</span>f),
    <span class="k">const</span> <a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;uvMax = <a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a>(<span class="mi">1.0</span>f, <span class="mi">1.0</span>f),
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> radius = <span class="mi">0.0</span>f) <span class="k">const</span>;</code></pre></div>

<p>A texture of the ImGui renderer (an ImTextureID, such as a scene picture&#x27;s render target) stretched over the rectangle (snapped), from <code>uvMin</code> to <code>uvMax</code> of the texture, untinted, its corners rounded by <code>radius</code> pixels. Pictures are data: no token colours them. Nothing for texture 0 or an empty rectangle.</p>

#### `kit` {#function-kit}

<div class="function-declaration" id="function-kit-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../kit-context/kit-kit-context.html">kit_context</a> *kit() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The kit context whose tokens it paints with; <code>nullptr</code> for a painter that draws nothing.</p>

#### `line` {#function-line}

<div class="function-declaration" id="function-line-1"><pre><code><span class="k">void</span> line(
    <span class="k">const</span> <a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;from,
    <span class="k">const</span> <a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;to,
    <a href="../tokens.html#symbol-kit-colour-token">colour_token</a> colour,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> thickness = <span class="mi">0.0</span>f) <span class="k">const</span>;</code></pre></div>

<p>A line from <code>from</code> to <code>to</code>, <code>thickness</code> pixels (0: <code>LINE_WIDTH</code>). A horizontal or vertical line is filled as a snapped rectangle, so it is crisp.</p>

#### `packed` {#function-packed}

<div class="function-declaration" id="function-packed-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-u32">u32</a> packed(
    <a href="../tokens.html#symbol-kit-colour-token">colour_token</a> colour) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The packed ImGui colour of a token (for code that must hand a colour to ImGui).</p>

#### `polygon` {#function-polygon}

<div class="function-declaration" id="function-polygon-1"><pre><code><span class="k">void</span> polygon(
    std::span&lt;<span class="k">const</span> <a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a>&gt; points,
    <a href="../tokens.html#symbol-kit-colour-token">colour_token</a> fill,
    <a href="../tokens.html#symbol-kit-colour-token">colour_token</a> edge,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> thickness = <span class="mi">0.0</span>f) <span class="k">const</span>;</code></pre></div>

<p>A convex shape through <code>points</code>, clockwise on the screen: filled with <code>fill</code>, then outlined with <code>edge</code>, <code>thickness</code> pixels (0: <code>LINE_WIDTH</code>) centred on its sides, with sharp corners. <code>CLEAR</code> leaves either out. Nothing for fewer than three points, more than 16, or a point that is not finite.</p>

<div class="function-declaration" id="function-polygon-2"><pre><code><span class="k">void</span> polygon(
    std::span&lt;<span class="k">const</span> <a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a>&gt; points,
    <span class="k">const</span> <a href="../../theme/theme-colour.html">theme_colour</a> &amp;fill,
    <span class="k">const</span> <a href="../../theme/theme-colour.html">theme_colour</a> &amp;edge,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> thickness = <span class="mi">0.0</span>f) <span class="k">const</span>;</code></pre></div>

<p>A convex polygon with literal colours, for Scene handles shaded from the current accent.</p>

#### `polyline` {#function-polyline}

<div class="function-declaration" id="function-polyline-1"><pre><code><span class="k">void</span> polyline(
    std::span&lt;<span class="k">const</span> <a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a>&gt; points,
    <a href="../tokens.html#symbol-kit-colour-token">colour_token</a> colour,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> thickness = <span class="mi">0.0</span>f) <span class="k">const</span>;</code></pre></div>

<p>An open line through <code>points</code> in order, <code>thickness</code> pixels (0: <code>LINE_WIDTH</code>), anti-aliased, each segment drawn on its own, so a sharp turn reaches no further than its point (a sparkline&#x27;s spike shows at its value; ImGui&#x27;s mitred joins reach up to ten times the width past it). Nothing for fewer than two points or a point that is not finite.</p>

#### `ring` {#function-ring}

<div class="function-declaration" id="function-ring-1"><pre><code><span class="k">void</span> ring(
    <span class="k">const</span> <a href="../layout/kit-rect.html">rect</a> &amp;area,
    <a href="../tokens.html#symbol-kit-colour-token">colour_token</a> colour,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> radius = <span class="mi">0.0</span>f,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> thickness = <span class="mi">0.0</span>f,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> offset = <span class="mi">0.0</span>f,
    <a href="../paint.html#symbol-kit-corner-flags">corner_flags</a> corners = corner_flags::ALL) <span class="k">const</span>;</code></pre></div>

<p>A ring drawn outside the rectangle (snapped): <code>offset</code> pixels away from its edge and <code>thickness</code> wide (0: <code>LINE_WIDTH</code>), covering exactly those pixels, its corners following <code>radius</code> at <code>corners</code> (the focus ring, the persisted field&#x27;s mark; a vector component joined to its axis tag rounds its outer side only).</p>

#### `shadow` {#function-shadow}

<div class="function-declaration" id="function-shadow-1"><pre><code><span class="k">void</span> shadow(
    <span class="k">const</span> <a href="../layout/kit-rect.html">rect</a> &amp;area,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> radius,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> size) <span class="k">const</span>;</code></pre></div>

<p>A soft shadow under a rectangle (popups, menus): <code>SHADOW_LAYERS</code> widening rounded rectangles of <code>SHADE</code> (black), <code>size</code> pixels beyond it and half of that lower, deepest at its edge; nothing for a shade without opacity.</p>

#### `stroke` {#function-stroke}

<div class="function-declaration" id="function-stroke-1"><pre><code><span class="k">void</span> stroke(
    <span class="k">const</span> <a href="../layout/kit-rect.html">rect</a> &amp;area,
    <a href="../tokens.html#symbol-kit-colour-token">colour_token</a> colour,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> radius = <span class="mi">0.0</span>f,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> thickness = <span class="mi">0.0</span>f,
    <a href="../paint.html#symbol-kit-corner-flags">corner_flags</a> corners = corner_flags::ALL) <span class="k">const</span>;</code></pre></div>

<p>An outline drawn inside the rectangle (snapped): <code>thickness</code> pixels (0: the <code>LINE_WIDTH</code> metric), covering exactly that many pixels inside each edge.</p>

#### `text` {#function-text}

<div class="function-declaration" id="function-text-1"><pre><code><a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> text(
    <a href="../tokens.html#symbol-kit-type-role">type_role</a> role,
    <span class="k">const</span> <a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;position,
    <a href="../tokens.html#symbol-kit-colour-token">colour_token</a> colour,
    std::string_view text) <span class="k">const</span>;</code></pre></div>

<p>A text in a role with its top-left corner at <code>position</code> (rounded); it goes to ImGui&#x27;s log when logging is on and to the recorded item. Returns its measured size.</p>

#### `text_in` {#function-text-in}

<div class="function-declaration" id="function-text-in-1"><pre><code><span class="k">void</span> text_in(
    <a href="../tokens.html#symbol-kit-type-role">type_role</a> role,
    <span class="k">const</span> <a href="../layout/kit-rect.html">rect</a> &amp;area,
    <a href="../tokens.html#symbol-kit-colour-token">colour_token</a> colour,
    std::string_view text,
    <a href="../paint.html#symbol-kit-text-align">text_align</a> align = text_align::LEFT,
    <a href="../paint.html#symbol-kit-text-cut">text_cut</a> cut = text_cut::CHARACTERS) <span class="k">const</span>;</code></pre></div>

<p>A text in a role inside a rectangle: centred vertically, placed along it by <code>align</code>, and cut with an ellipsis when it is more than 1/16 px wider than the rectangle (a rectangle measured for the text can come out a few ulps narrower), where <code>cut</code> says; a rectangle without width (0 or less) shows none of it. The full text is still logged and recorded.</p>

#### `tokens` {#function-tokens}

<div class="function-declaration" id="function-tokens-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../tokens/kit-token-set.html">token_set</a> &amp;tokens() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The tokens of its kit context; empty tokens for a painter that draws nothing.</p>

#### `window` {#function-window}

<div class="function-declaration" id="function-window-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="kit-painter.html">painter</a> window(
    <a href="../../../../engine/core/types.html#symbol-u32">u32</a> recordItem = NO_RECORD_ITEM);</code></pre></div>

<p>A painter over the current ImGui window&#x27;s draw list with the current kit context. Asserts that both exist; without them (a build without asserts) it is a painter that draws nothing. It reads the window without marking it written, so painting right after <code>Begin()</code> leaves <code>IsItemHovered()</code> working for the title bar or tab.</p>

### Private

#### `record_text` {#function-record-text}

<div class="function-declaration" id="function-record-text-1"><pre><code><span class="k">void</span> record_text(
    std::string_view text,
    <span class="k">bool</span> whole) <span class="k">const</span>;</code></pre></div>

#### `usable` {#function-usable}

<div class="function-declaration" id="function-usable-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> usable() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
