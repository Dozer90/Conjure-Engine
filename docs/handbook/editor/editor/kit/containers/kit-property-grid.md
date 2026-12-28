---
kind: class
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [containers.h](../containers.md)

# kit::property_grid
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/containers.h` |
| Source File Path | `engine/src/editor/kit/containers.cpp` |
| C++ guides | [The editor](../../guides/index.md), [The widget kit](../../guides/widget-kit.md) |

## Syntax

```cpp
class CONJURE_API property_grid final
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">explicit</span> property_grid(
    std::string_view key,
    <span class="k">const</span> <a href="kit-property-grid-props.html">property_grid_props</a> &amp;props = {});</code></td><td>Opens a grid at the layout cursor; <code>key</code> scopes the ids inside.</td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Additional constructor overloads have been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~property_grid();</code></td><td>Closes the grid: a pending request not met counts a miss (dropped at <code>REVEAL_PATIENCE</code>).</td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mClickedKey</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mHoldKey</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mKit</code></td><td><code class="signature"><a href="../kit-context/kit-kit-context.html">kit_context</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLabelWidth</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLeastLabel</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLeft</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMet</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMostLabel</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPage</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Persist<wbr>Scope</code></td><td><code class="signature">std::string_view</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPinColumn</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mResizable</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mReveal</code></td><td><code class="signature"><a href="kit-property-reveal.html">property_reveal</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRuleNext</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTitled</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTop</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mWidth</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `label_width` {#function-label-width}

<div class="function-declaration" id="function-label-width-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-f32">f32</a> label_width() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The rows&#x27; label slot in pixels at the kit&#x27;s scale of a section not dragged (a section&#x27;s own is its <code><a href="#function-label-width-1">label_width</a>()</code>). A label wider than this is cut at a character (<code><a href="kit-property-row.html">property_row</a></code>).</p>

#### `left` {#function-left}

<div class="function-declaration" id="function-left-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-f32">f32</a> left() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The grid&#x27;s left edge, in screen pixels.</p>

#### `pin_column` {#function-pin-column}

<div class="function-declaration" id="function-pin-column-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> pin_column() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while pins exist (play, <code>property_grid_props::pinColumn</code>): section headers show their pins.</p>

#### `reveal` {#function-reveal}

<div class="function-declaration" id="function-reveal-1"><pre><code><span class="k">bool</span> reveal(
    std::string_view key,
    <span class="k">const</span> <a href="../layout/kit-rect.html">rect</a> &amp;bounds);</code></pre></div>

<p>A custom block of the grid (the inspector&#x27;s entity block) at <code>bounds</code>, revealed by its key: when the pending request names <code>key</code> as its section with no row, the block is scrolled into view and its highlight starts. Paints the block&#x27;s highlight while it lasts, behind what is drawn after this call (call it before the block&#x27;s contents). True while a highlight is painted.</p>

#### `section_open` {#function-section-open}

<div class="function-declaration" id="function-section-open-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> section_open(
    std::string_view key,
    <span class="k">bool</span> defaultOpen = true) <span class="k">const</span>;</code></pre></div>

<p>True when the section <code>key</code> of this grid opens in this frame: its open state as kept (<code>defaultOpen</code> until it is first toggled) or a pending reveal of it. Read before the section, to skip the work of a closed one (the inspector reads a component&#x27;s value only for an open section).</p>

#### `width` {#function-width}

<div class="function-declaration" id="function-width-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-f32">f32</a> width() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The grid&#x27;s width, in pixels.</p>

### Private

#### `hold_height` {#function-hold-height}

<div class="function-declaration" id="function-hold-height-1"><pre><code><span class="k">void</span> hold_height();</code></pre></div>

<p>After a click folded a section near the end of a scrolled window, room below the grid that keeps the window from scrolling while the click may still become a double click.</p>

#### `lit` {#function-lit}

<div class="function-declaration" id="function-lit-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> lit(
    <a href="../../../../engine/core/types.html#symbol-u32">u32</a> id) <span class="k">const</span>;</code></pre></div>

<p>True while the reveal&#x27;s highlight of <code>id</code> shows (its band lies under what the header or row draws).</p>

#### `note_header_click` {#function-note-header-click}

<div class="function-declaration" id="function-note-header-click-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> note_header_click(
    <a href="../../../../engine/core/types.html#symbol-u32">u32</a> section,
    <span class="k">bool</span> folded);</code></pre></div>

<p>Notes a click on the header <code>section</code>, which the click <code>folded</code> or opened; <code>true</code> when it is the second of a double click whose first was on the same header.</p>

#### `paint_highlight` {#function-paint-highlight}

<div class="function-declaration" id="function-paint-highlight-1"><pre><code><span class="k">void</span> paint_highlight(
    <span class="k">const</span> <a href="../layout/kit-rect.html">rect</a> &amp;bounds,
    <a href="../../../../engine/core/types.html#symbol-u32">u32</a> id) <span class="k">const</span>;</code></pre></div>

#### `scroll_to` {#function-scroll-to}

<div class="function-declaration" id="function-scroll-to-1"><pre><code><span class="k">void</span> scroll_to(
    <span class="k">const</span> <a href="../layout/kit-rect.html">rect</a> &amp;bounds) <span class="k">const</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-legacy-anchors:start -->
<a id="function-divider-strip"></a>
<a id="function-divider-strip-1"></a>
<a id="function-note-row"></a>
<a id="function-note-row-1"></a>
<a id="function-resize-grip"></a>
<a id="function-resize-grip-1"></a>
<!-- doc-legacy-anchors:end -->
