---
kind: class
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [views.h](../views.md)

# kit::list_view
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/views.h` |
| Source File Path | `engine/src/editor/kit/views.cpp` |
| C++ guides | [The editor](../../guides/index.md), [The widget kit](../../guides/widget-kit.md) |

## Syntax

```cpp
class CONJURE_API list_view final
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">list_view(
    std::string_view key,
    <span class="k">const</span> <a href="kit-list-view-props.html">list_view_props</a> &amp;props);</code></td><td>Opens the view&#x27;s window at the layout cursor, clear over the panel. Asserts without a key.</td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Additional constructor overloads have been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~list_view();</code></td><td>Ends the rows (when the caller stopped early), keeps a following view at its bottom and closes the view&#x27;s window.</td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mAtBottom</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mColumns</code></td><td><code class="signature"><a href="kit-log-line-columns.html">log_line_columns</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFinished</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFrame</code></td><td><code class="signature"><a href="../views.html">detail::view_frame</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Line<wbr>Activated</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mProps</code></td><td><code class="signature"><a href="kit-list-view-props.html">list_view_props</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mStepped</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `at_bottom` {#function-at-bottom}

<div class="function-declaration" id="function-at-bottom-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> at_bottom() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while the view was at its bottom as the frame began (a following view then stays there).</p>

#### `entry` {#function-entry}

<div class="function-declaration" id="function-entry-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> entry(
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> index,
    <span class="k">const</span> <a href="kit-history-entry.html">history_entry</a> &amp;entry);</code></pre></div>

<p>Draws history entry <code>index</code> of the current run (a <code>HISTORY_ROW</code> item keyed &quot;row&quot; under its index); <code>true</code> in the frame it is pressed (never while disabled). Asserts on a <code>LOG</code> list.</p>

#### `first` {#function-first}

<div class="function-declaration" id="function-first-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-usize">usize</a> first() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The first row of the current run.</p>

#### `first_visible` {#function-first-visible}

<div class="function-declaration" id="function-first-visible-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-usize">usize</a> first_visible() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>First row in view, including a partly scrolled row. A run may start earlier for keyboard navigation.</p>

#### `last` {#function-last}

<div class="function-declaration" id="function-last-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-usize">usize</a> last() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>One past the last row of the current run.</p>

#### `line` {#function-line}

<div class="function-declaration" id="function-line-1"><pre><code><span class="k">bool</span> line(
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> index,
    <span class="k">const</span> <a href="kit-log-line.html">log_line</a> &amp;line);</code></pre></div>

<p>Draws log line <code>index</code> of the current run (a passive <code>LOG_ROW</code> item keyed &quot;row&quot; under its index, recording the whole message). A pressable one takes the pointer: <code>true</code> in the frame it is clicked, once for a double click (never while disabled); <code>false</code> for every other line. Asserts on a <code>HISTORY</code> list.</p>

#### `line_activated` {#function-line-activated}

<div class="function-declaration" id="function-line-activated-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> line_activated() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when the line drawn last was double clicked in this frame: <code><a href="#function-line-1">line</a>()</code> told of the first click only.</p>

#### `reveal` {#function-reveal}

<div class="function-declaration" id="function-reveal-1"><pre><code><span class="k">void</span> reveal(
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> row);</code></pre></div>

<p>Scrolls the view so row <code>row</code> shows (centred when it was outside). Before the first <code><a href="#function-step-1">step</a>()</code>; nothing for a row past the end.</p>

#### `step` {#function-step}

<div class="function-declaration" id="function-step-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> step();</code></pre></div>

<p>The next run of rows to draw (<code>tree_view::step</code>).</p>

### Private

#### `finish` {#function-finish}

<div class="function-declaration" id="function-finish-1"><pre><code><span class="k">void</span> finish();</code></pre></div>

#### `resize_grips` {#function-resize-grips}

<div class="function-declaration" id="function-resize-grips-1"><pre><code><span class="k">void</span> resize_grips(
    <span class="k">const</span> <a href="../layout/kit-rect.html">rect</a> &amp;firstRow);</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
