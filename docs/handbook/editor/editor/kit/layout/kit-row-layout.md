---
kind: class
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [layout.h](../layout.md)

# kit::row_layout
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/layout.h` |
| Source File Path | `engine/src/editor/kit/layout.cpp` |
| API ↗ | [The editor](../../../../../api/editor/index.md), [The widget kit](../../../../../api/editor/widget-kit.md) |

## Syntax

```cpp
class CONJURE_API row_layout
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">explicit</span> row_layout(
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> gap = <span class="mi">0.0</span>f,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> paddingStart = <span class="mi">0.0</span>f,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> paddingEnd = <span class="mi">0.0</span>f) <span class="k">noexcept</span>;</code></td><td>An empty row; negative or non-finite gaps and paddings count as 0.</td></tr>
</tbody>
</table>



## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mCount</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mGap</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPaddingEnd</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Padding<wbr>Start</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSlots</code></td><td><code class="signature">std::<wbr>array&lt;<wbr>slot,<wbr> MAX_<wbr>ROW_<wbr>SLOTS&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `add` {#function-add}

<div class="function-declaration" id="function-add-1"><pre><code><a href="../../../../engine/core/types.html#symbol-usize">usize</a> add(
    <span class="k">const</span> <a href="kit-slot.html">slot</a> &amp;value) <span class="k">noexcept</span>;</code></pre></div>

<p>Appends any slot (the forms above call this).</p>

#### `arrange` {#function-arrange}

<div class="function-declaration" id="function-arrange-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="kit-row-arrangement.html">row_arrangement</a> arrange(
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> origin,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> extent) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Places the slots in the span from <code>origin</code> over <code>extent</code>: the padding, then each slot and a gap between neighbours. The free space (extent less padding, gaps and every slot&#x27;s size, <code>FILL</code> slots counted at their least size) is shared among the <code>FILL</code> slots by weight on top of their least size; when it is negative every <code>FILL</code> slot keeps its least size and <code>overflow</code> reports the excess. Without <code>FILL</code> slots the free space stays at the end. Positions are exact (no rounding): callers snap to pixels where they draw.</p>

#### `at` {#function-at}

<div class="function-declaration" id="function-at-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="kit-slot.html">slot</a> &amp;at(
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> index) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The slot at <code>index</code>, in the order the slots were added. Asserts past the last slot; in a build without asserts it returns the first slot (a default one in an empty row).</p>

#### `empty` {#function-empty}

<div class="function-declaration" id="function-empty-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> empty() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when the row holds no slot.</p>

#### `fill` {#function-fill}

<div class="function-declaration" id="function-fill-1"><pre><code><a href="../../../../engine/core/types.html#symbol-usize">usize</a> fill(
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> weight = <span class="mi">1.0</span>f,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> minimum = <span class="mi">0.0</span>f) <span class="k">noexcept</span>;</code></pre></div>

<p>Appends a slot that takes <code>weight</code> shares of the free space (weights at or below 0 count as 1), never less than <code>minimum</code>.</p>

#### `fit` {#function-fit}

<div class="function-declaration" id="function-fit-1"><pre><code><a href="../../../../engine/core/types.html#symbol-usize">usize</a> fit(
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> measuredSize) <span class="k">noexcept</span>;</code></pre></div>

<p>Appends a slot whose size is its measured content (as <code><a href="#function-fixed-1">fixed</a>()</code>).</p>

#### `fixed` {#function-fixed}

<div class="function-declaration" id="function-fixed-1"><pre><code><a href="../../../../engine/core/types.html#symbol-usize">usize</a> fixed(
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> size) <span class="k">noexcept</span>;</code></pre></div>

<p>Appends a slot of exactly <code>size</code> (negative or non-finite: 0). Asserts when the row is full; in a build without asserts the slot is dropped. Returns the slot&#x27;s index.</p>

#### `from_template` {#function-from-template}

<div class="function-declaration" id="function-from-template-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="../../../../engine/core/result/result.html">core::result</a>&lt;<a href="kit-row-layout.html">row_layout</a>&gt; from_template(
    std::string_view tracks,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> gap = <span class="mi">0.0</span>f,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> paddingStart = <span class="mi">0.0</span>f,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> paddingEnd = <span class="mi">0.0</span>f);</code></pre></div>

<p>Parses a CSS-like track list, the form tables use: lengths in pixels (&quot;150&quot;), fractions (&quot;1fr&quot;, &quot;2.5fr&quot;) and &quot;fit:&lt;pixels&gt;&quot; for a measured column, separated by spaces, with the given gap and padding. Fails with <code>INVALID_ARGUMENT</code> for an empty list, a track that is none of these forms, a negative or non-finite number or more than <code>MAX_ROW_SLOTS</code> tracks; the message names the offending track and its position.</p>

#### `gap` {#function-gap}

<div class="function-declaration" id="function-gap-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-f32">f32</a> gap() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The gap between neighbouring slots (0 for a negative or non-finite one given).</p>

#### `minimum_extent` {#function-minimum-extent}

<div class="function-declaration" id="function-minimum-extent-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-f32">f32</a> minimum_extent() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The least extent the row needs: padding, gaps and every slot&#x27;s size (<code>FILL</code> at its least size).</p>

#### `size` {#function-size}

<div class="function-declaration" id="function-size-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-usize">usize</a> size() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>How many slots the row holds (at most <code>MAX_ROW_SLOTS</code>).</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
