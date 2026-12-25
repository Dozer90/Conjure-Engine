---
kind: class
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [views.h](../views.md)

# kit::table_view
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/views.h` |
| Source File Path | `engine/src/editor/kit/views.cpp` |
| C++ guides | [The editor](../../guides/index.md), [The widget kit](../../guides/widget-kit.md) |

## Syntax

```cpp
class CONJURE_API table_view final
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">table_view(
    std::string_view key,
    <span class="k">const</span> <a href="kit-table-view-props.html">table_view_props</a> &amp;props);</code></td><td>Takes the header&#x27;s row at the layout cursor, reads the order and the column widths the header last left, and opens the rows&#x27; window below it. Asserts without a key or with more than <code>MAX_ROW_SLOTS</code> columns (a build without asserts uses the first <code>MAX_ROW_SLOTS</code>).</td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Additional constructor overloads have been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~table_view();</code></td><td>Ends the rows (when the caller stopped early), closes the rows&#x27; window and draws the header over the rows&#x27; columns; a click or drag there takes effect from the next frame.</td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mColumns</code></td><td><code class="signature"><a href="../layout/kit-row-arrangement.html">row_arrangement</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mCursor</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mCursorFound</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mCursorId</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mCursorLost</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFinished</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFrame</code></td><td><code class="signature"><a href="../views.html">detail::view_frame</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mHeader</code></td><td><code class="signature"><a href="../layout/kit-rect.html">rect</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mId</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mKeyMoved</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mProps</code></td><td><code class="signature"><a href="kit-table-view-props.html">table_view_props</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRowsBottom</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRowsClip</code></td><td><code class="signature"><a href="../layout/kit-rect.html">rect</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRowsGrips</code></td><td><code class="signature">std::<wbr>array&lt;<wbr>rows_<wbr>grip,<wbr> MAX_<wbr>ROW_<wbr>SLOTS&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRowsPaint</code></td><td><code class="signature">std::optional&lt;<a href="../paint/kit-painter.html">painter</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSort</code></td><td><code class="signature"><a href="kit-table-sort.html">table_sort</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSortChanged</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `columns` {#function-columns}

<div class="function-declaration" id="function-columns-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../layout/kit-row-arrangement.html">row_arrangement</a> &amp;columns() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The columns across the rows&#x27; window this frame (their boxes along x).</p>

#### `first` {#function-first}

<div class="function-declaration" id="function-first-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-usize">usize</a> first() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The first row of the current run.</p>

#### `has_keyboard` {#function-has-keyboard}

<div class="function-declaration" id="function-has-keyboard-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> has_keyboard() <span class="k">const</span>;</code></pre></div>

<p>True while the view has the keyboard, no text is typed and it is not disabled: the panel&#x27;s own keys for the selection (Delete) apply.</p>

#### `last` {#function-last}

<div class="function-declaration" id="function-last-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-usize">usize</a> last() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>One past the last row of the current run.</p>

#### `reveal` {#function-reveal}

<div class="function-declaration" id="function-reveal-1"><pre><code><span class="k">void</span> reveal(
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> row);</code></pre></div>

<p>Scrolls the rows so row <code>row</code> shows (centred when it was outside). Before the first <code><a href="#function-step-1">step</a>()</code>; nothing for a row past the end.</p>

#### `sort` {#function-sort}

<div class="function-declaration" id="function-sort-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="kit-table-sort.html">table_sort</a> &amp;sort() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The order to show the rows in: <code>props.sort</code> until the header is first clicked, then the header&#x27;s. Known from construction, so the caller sorts its rows before it draws them.</p>

#### `sort_changed` {#function-sort-changed}

<div class="function-declaration" id="function-sort-changed-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> sort_changed() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True in the frame after a click on the header changed the order: the caller sorts its rows again.</p>

#### `step` {#function-step}

<div class="function-declaration" id="function-step-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> step();</code></pre></div>

<p>The next run of rows to draw (<code>tree_view::step</code>).</p>

### Private

#### `begin_keyboard` {#function-begin-keyboard}

<div class="function-declaration" id="function-begin-keyboard-1"><pre><code><span class="k">void</span> begin_keyboard();</code></pre></div>

#### `draw_header` {#function-draw-header}

<div class="function-declaration" id="function-draw-header-1"><pre><code><span class="k">void</span> draw_header();</code></pre></div>

#### `finish` {#function-finish}

<div class="function-declaration" id="function-finish-1"><pre><code><span class="k">void</span> finish();</code></pre></div>

#### `keep_keyboard` {#function-keep-keyboard}

<div class="function-declaration" id="function-keep-keyboard-1"><pre><code><span class="k">void</span> keep_keyboard();</code></pre></div>

#### `paint_divider` {#function-paint-divider}

<div class="function-declaration" id="function-paint-divider-1"><pre><code><span class="k">void</span> paint_divider(
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> left,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> width,
    <span class="k">bool</span> headerVisible) <span class="k">const</span>;</code></pre></div>

#### `rows_grips` {#function-rows-grips}

<div class="function-declaration" id="function-rows-grips-1"><pre><code><span class="k">void</span> rows_grips();</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
