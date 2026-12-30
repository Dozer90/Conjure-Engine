---
kind: class
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [containers.h](../containers.md)

# kit::property_section
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/containers.h` |
| Source File Path | `engine/src/editor/kit/containers.cpp` |
| C++ guides | [The editor](../../guides/index.md), [The widget kit](../../guides/widget-kit.md) |

## Syntax

```cpp
class CONJURE_API property_section final : public layout_host
```

## Inheritance Hierarchy


[`kit::layout_host`](../widget/kit-layout-host.md) → `kit::property_section`

## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">property_section(
    <a href="kit-property-grid.html">property_grid</a> &amp;grid,
    std::string_view key,
    <span class="k">const</span> <a href="kit-property-section-props.html">property_section_props</a> &amp;props);</code></td><td>Submits the line above and the header at the layout cursor and, when the section is open, makes it the layout host. A pending reveal of this section opens it.</td></tr>
</tbody>
</table>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~property_section() <span class="k">override</span>;</code></td><td>Ends the body (its bottom padding) and puts the layout cursor below the section.</td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mBodyLeft</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mBodyRight</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mBottom</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mChange</code></td><td><code class="signature"><a href="../layout/kit-rect.html">rect</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mChangeDots</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mChangeLabel</code></td><td><code class="signature">std::<wbr>array&lt;<wbr><span class="k">char</span>,<wbr> MAX_<wbr>CHANGE_<wbr>LABEL&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Change<wbr>Label<wbr>Length</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Check<wbr>Pressed</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mCursor</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDepth</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDividerX</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Ends<wbr>In<wbr>Heading</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mGrid</code></td><td><code class="signature"><a href="kit-property-grid.html">property_grid</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mHeader</code></td><td><code class="signature"><a href="../layout/kit-rect.html">rect</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mId</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mKit</code></td><td><code class="signature"><a href="../kit-context/kit-kit-context.html">kit_context</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLabelWidth</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLateDot</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLines</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMenuAt</code></td><td><code class="signature"><a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a></code></td><td><code class="signature"><a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a>(<span class="mi">0.0</span>f)</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Menu<wbr>Requested</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mOpen</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Open<wbr>Requested</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Piece<wbr>Bottoms</code></td><td><code class="signature">std::<wbr>array&lt;<wbr>f32,<wbr> MAX_<wbr>DIVIDER_<wbr>PIECES&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPieceCount</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPieceHasRow</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPiecesFull</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPieceTop</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPieceTops</code></td><td><code class="signature">std::<wbr>array&lt;<wbr>f32,<wbr> MAX_<wbr>DIVIDER_<wbr>PIECES&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPinPressed</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Previous<wbr>Host</code></td><td><code class="signature"><a href="../widget/kit-layout-host.html">layout_host</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRevealHere</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRowOpen</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTop</code></td><td><code class="signature"><a href="../widget/kit-layout-state.html">layout_state</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mWidthKey</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `check_pressed` {#function-check-pressed}

<div class="function-declaration" id="function-check-pressed-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> check_pressed() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True in the frame the header&#x27;s checkbox was pressed (the caller turns <code>checked</code> over).</p>

#### `depth` {#function-depth}

<div class="function-declaration" id="function-depth-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-u32">u32</a> depth() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>How many groups are open around the next line.</p>

#### `header` {#function-header}

<div class="function-declaration" id="function-header-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../layout/kit-rect.html">rect</a> &amp;header() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The header&#x27;s rectangle (without the line above).</p>

#### `id` {#function-id}

<div class="function-declaration" id="function-id-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-u32">u32</a> id() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The header&#x27;s ImGui id (its key in the grid&#x27;s id scope).</p>

#### `label_width` {#function-label-width}

<div class="function-declaration" id="function-label-width-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-f32">f32</a> label_width() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The rows&#x27; label slot in pixels at the kit&#x27;s scale: in a resizable grid this section&#x27;s own (its width key&#x27;s) as dragged, <code>initialLabelWidth</code> or the grid&#x27;s <code><a href="#function-label-width-1">label_width</a>()</code> until then. A label wider than this is cut at a character (<code><a href="kit-property-row.html">property_row</a></code>).</p>

#### `menu_at` {#function-menu-at}

<div class="function-declaration" id="function-menu-at-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;menu_at() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Where the right button was released for the context menu, in screen pixels.</p>

#### `menu_requested` {#function-menu-requested}

<div class="function-declaration" id="function-menu-requested-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> menu_requested() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True in the frame the right button was released over the header after going down there, with no item active: open the section&#x27;s context menu (Remove, Copy as JSON) at <code><a href="#function-menu-at-1">menu_at</a>()</code>.</p>

#### `note` {#function-note}

<div class="function-declaration" id="function-note-1"><pre><code><span class="k">void</span> note(
    std::string_view text,
    <a href="../tokens.html#symbol-kit-colour-token">colour_token</a> colour = colour_token::FAINT);</code></pre></div>

<p>An inline note on a line of its own: <code>CAPTION</code> in <code>colour</code> (faint: &quot;(no editable data)&quot;; error: a read that failed), ellipsised at the body&#x27;s width. Placed as <code><a href="#function-place-1">place</a>()</code> places it, so its box covers the divider.</p>

#### `open` {#function-open}

<div class="function-declaration" id="function-open-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> open() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while the section is open: submit its rows then (a row of a closed section asserts).</p>

#### `open_requested` {#function-open-requested}

<div class="function-declaration" id="function-open-requested-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> open_requested() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True in the frame a double click on the header ended, both clicks on this header outside its trailing parts: open what the section stands for (a script&#x27;s file). Each click folds or unfolds the section as one alone does, so it ends as it was.</p>

#### `pin_pressed` {#function-pin-pressed}

<div class="function-declaration" id="function-pin-pressed-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> pin_pressed() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True in the frame the header&#x27;s pin was pressed (never while covered).</p>

#### `place` {#function-place}

<div class="function-declaration" id="function-place-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../layout/kit-rect.html">rect</a> place(
    <span class="k">const</span> <a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;size) <span class="k">override</span>;</code></pre></div>

<p>The next line of the body for a widget of <code>size</code>: at the body&#x27;s left (past the indent of the groups around it), <code>size.x</code> wide (0 or more than the body: the body&#x27;s width), <code>size.y</code> tall; the body advances past it and <code>GAP_SECTION_ROW</code>. A line across the divider&#x27;s x covers the divider: its line stops at the line&#x27;s top and goes on below it, so it never crosses what is drawn there.</p>

#### `revealing` {#function-revealing}

<div class="function-declaration" id="function-revealing-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> revealing(
    std::string_view key) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True if a pending reveal in this section targets the row or one of its values.</p>

#### `subheading` {#function-subheading}

<div class="function-declaration" id="function-subheading-1"><pre><code><span class="k">void</span> subheading(
    std::string_view text);</code></pre></div>

<p>A heading inside the body: a 1 px line across it, then <code>text</code> in <code>HEADING</code> strong (&quot;Advanced&quot;). Under it the rows go on as before.</p>

#### `values_width` {#function-values-width}

<div class="function-declaration" id="function-values-width-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-f32">f32</a> values_width() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>How wide a row&#x27;s values are (<code>property_row::values()</code>), in pixels, for a caller that has to know it before the row: what wraps to it sets the row&#x27;s height (<code>property_row_props::height</code>).</p>

### Private

#### `cover` {#function-cover}

<div class="function-declaration" id="function-cover-1"><pre><code><span class="k">void</span> cover(
    <span class="k">const</span> <a href="../layout/kit-rect.html">rect</a> &amp;area) <span class="k">noexcept</span>;</code></pre></div>

#### `divider_strip` {#function-divider-strip}

<div class="function-declaration" id="function-divider-strip-1"><pre><code><span class="k">void</span> divider_strip(
    std::string_view widthName);</code></pre></div>

#### `end_piece` {#function-end-piece}

<div class="function-declaration" id="function-end-piece-1"><pre><code><span class="k">void</span> end_piece(
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> bottom) <span class="k">noexcept</span>;</code></pre></div>

#### `heading_line` {#function-heading-line}

<div class="function-declaration" id="function-heading-line-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../layout/kit-rect.html">rect</a> heading_line(
    std::string_view text,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> top);</code></pre></div>

#### `indent` {#function-indent}

<div class="function-declaration" id="function-indent-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-f32">f32</a> indent() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `note_row` {#function-note-row}

<div class="function-declaration" id="function-note-row-1"><pre><code><span class="k">void</span> note_row() <span class="k">noexcept</span>;</code></pre></div>

#### `open_page` {#function-open-page}

<div class="function-declaration" id="function-open-page-1"><pre><code><span class="k">void</span> open_page(
    std::string_view key,
    <span class="k">const</span> <a href="kit-property-section-props.html">property_section_props</a> &amp;props);</code></pre></div>

#### `paint_divider` {#function-paint-divider}

<div class="function-declaration" id="function-paint-divider-1"><pre><code><span class="k">void</span> paint_divider();</code></pre></div>

#### `resolve_width` {#function-resolve-width}

<div class="function-declaration" id="function-resolve-width-1"><pre><code><span class="k">void</span> resolve_width(
    <a href="../../../../engine/core/types.html#symbol-u32">u32</a> widthScope,
    std::string_view widthName);</code></pre></div>

#### `row_gap` {#function-row-gap}

<div class="function-declaration" id="function-row-gap-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-f32">f32</a> row_gap() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `row_height` {#function-row-height}

<div class="function-declaration" id="function-row-height-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-f32">f32</a> row_height() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `slots_of` {#function-slots-of}

<div class="function-declaration" id="function-slots-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="kit-property-row-slots.html">property_row_slots</a> slots_of(
    <span class="k">const</span> <a href="../layout/kit-rect.html">rect</a> &amp;row) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `take_line` {#function-take-line}

<div class="function-declaration" id="function-take-line-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../layout/kit-rect.html">rect</a> take_line(
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> height);</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
