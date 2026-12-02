---
kind: class
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [containers.h](../containers.md)

# kit::toolbar_strip
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/containers.h` |
| Source File Path | `engine/src/editor/kit/containers.cpp` |
| API ↗ | [The editor](../../../../../api/editor/index.md), [The widget kit](../../../../../api/editor/widget-kit.md) |

## Syntax

```cpp
class CONJURE_API toolbar_strip final : public layout_host
```

## Inheritance Hierarchy


[`kit::layout_host`](../widget/kit-layout-host.md) → `kit::toolbar_strip`

## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">explicit</span> toolbar_strip(
    std::string_view key,
    <a href="../containers.html#symbol-kit-strip-size">strip_size</a> size = strip_size::MAIN);</code></td><td>Opens a strip at the layout cursor across the width left on the line, paints its fill (<code>MAIN</code>) and its bottom line, and makes it the kit&#x27;s layout host. <code>key</code> names it in the frame record and keys its state.</td></tr>
</tbody>
</table>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~toolbar_strip() <span class="k">override</span>;</code></td><td>Closes the strip: merges the draw layers, records this frame&#x27;s totals for the spacers, restores the previous host and puts the layout cursor below the strip.</td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mAfter</code></td><td><code class="signature"><a href="../widget/kit-layout-state.html">layout_state</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mBounds</code></td><td><code class="signature"><a href="../layout/kit-rect.html">rect</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mCursor</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFixedWidth</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mGap</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mHidden</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mId</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mInGroup</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mItems</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mKit</code></td><td><code class="signature"><a href="../kit-context/kit-kit-context.html">kit_context</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mKnown</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Last<wbr>Fixed<wbr>Width</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLastWeights</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPadding</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Previous<wbr>Host</code></td><td><code class="signature"><a href="../widget/kit-layout-host.html">layout_host</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSplitter</code></td><td><code class="signature"><a href="../containers.html">ImDrawListSplitter</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mWeights</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `bounds` {#function-bounds}

<div class="function-declaration" id="function-bounds-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../layout/kit-rect.html">rect</a> &amp;bounds() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The strip without its bottom line.</p>

#### `hidden` {#function-hidden}

<div class="function-declaration" id="function-hidden-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> hidden() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True in a frame whose items after the first spacer are hidden (the strip has no last frame yet).</p>

#### `next_start` {#function-next-start}

<div class="function-declaration" id="function-next-start-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-f32">f32</a> next_start() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Where the next item would start, its gap included.</p>

#### `place` {#function-place}

<div class="function-declaration" id="function-place-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../layout/kit-rect.html">rect</a> place(
    <span class="k">const</span> <a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;size) <span class="k">override</span>;</code></pre></div>

<p>The next widget&#x27;s rectangle: after a gap (from the second item on), its measured width, its height centred in the strip.</p>

#### `separator` {#function-separator}

<div class="function-declaration" id="function-separator-1"><pre><code><span class="k">void</span> separator();</code></pre></div>

<p>A 1 x 20 separator in controlLine (.sep), centred vertically.</p>

#### `slot` {#function-slot}

<div class="function-declaration" id="function-slot-1"><pre><code><a href="../layout/kit-rect.html">rect</a> slot(
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> width);</code></pre></div>

<p>A fixed-width slot of the strip&#x27;s full height (a column of a row, a label), placed like a widget.</p>

#### `spacer` {#function-spacer}

<div class="function-declaration" id="function-spacer-1"><pre><code><a href="../layout/kit-rect.html">rect</a> spacer(
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> weight = <span class="mi">1.0</span>f);</code></pre></div>

<p>A flexible space: its share by <code>weight</code> (at or below 0: 1) of what the last frame&#x27;s items left free. Returns its rectangle (the strip&#x27;s full height), so a filling widget may be placed in it.</p>

### Private

#### `open_layers` {#function-open-layers}

<div class="function-declaration" id="function-open-layers-1"><pre><code><span class="k">void</span> open_layers();</code></pre></div>

#### `paint_behind` {#function-paint-behind}

<div class="function-declaration" id="function-paint-behind-1"><pre><code><span class="k">void</span> paint_behind(
    <span class="k">const</span> <a href="../layout/kit-rect.html">rect</a> &amp;area,
    <a href="../tokens.html#symbol-kit-colour-token">colour_token</a> colour,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> radius);</code></pre></div>

#### `take` {#function-take}

<div class="function-declaration" id="function-take-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../layout/kit-rect.html">rect</a> take(
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> width,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> height,
    <span class="k">bool</span> counts);</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
