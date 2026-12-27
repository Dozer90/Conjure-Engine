---
kind: class
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [views.h](../views.md)

# kit::table_row
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/views.h` |
| Source File Path | `engine/src/editor/kit/views.cpp` |
| C++ guides | [The editor](../../guides/index.md), [The widget kit](../../guides/widget-kit.md) |

## Syntax

```cpp
class CONJURE_API table_row final
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">table_row(
    <a href="kit-table-view.html">table_view</a> &amp;table,
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> index,
    <span class="k">const</span> <a href="kit-table-row-props.html">table_row_props</a> &amp;props = {});</code></td><td>Draws row <code>index</code> of the table&#x27;s current run.</td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Additional constructor overloads have been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~table_row();</code></td><td>Puts the layout cursor under the row and closes its id scope.</td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mActivated</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mAfter</code></td><td><code class="signature"><a href="../widget/kit-layout-state.html">layout_state</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mBounds</code></td><td><code class="signature"><a href="../layout/kit-rect.html">rect</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDisabled</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLook</code></td><td><code class="signature"><a href="../record.html#symbol-kit-item-state-flags">item_state_flags</a></code></td><td><code class="signature">item_<wbr>state_<wbr>flags::<wbr>NONE</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mOpen</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPressed</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mReached</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRecordItem</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature">NO_RECORD_ITEM</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mScope</code></td><td><code class="signature">std::optional&lt;<a href="../widget/kit-id-scope.html">id_scope</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSelected</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTable</code></td><td><code class="signature"><a href="kit-table-view.html">table_view</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `activated` {#function-activated}

<div class="function-declaration" id="function-activated-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> activated() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True in the frame the row was double-clicked (as the second click went down), or Enter (or the keypad&#x27;s) went down while the keyboard is on the row: ImGui&#x27;s activation while its keyboard cursor shows, or an Enter it left unclaimed while the row holds the focus a click gave it. A selectable table&#x27;s row only, never while disabled. The caller opens what the row stands for.</p>

#### `bounds` {#function-bounds}

<div class="function-declaration" id="function-bounds-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../layout/kit-rect.html">rect</a> &amp;bounds() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The row&#x27;s rectangle (the view&#x27;s width by <code>TABLE_ROW</code>, its rule included).</p>

#### `cell` {#function-cell}

<div class="function-declaration" id="function-cell-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../layout/kit-rect.html">rect</a> cell(
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> column) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The rectangle of cell <code>column</code> (its column&#x27;s box by the row&#x27;s height, above the rule); empty past the last column.</p>

#### `draw_icon` {#function-draw-icon}

<div class="function-declaration" id="function-draw-icon-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../layout/kit-rect.html">rect</a> draw_icon(
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> column,
    std::string_view name,
    <span class="k">bool</span> dimmed = false) <span class="k">const</span>;</code></pre></div>

<p>Paints the icon in the first <code>ICON</code> pixels of the cell and returns the area after its gap. Use this for a rename field in place of the text. A dimmed icon uses <code>DIMMED_TEXT</code> for every paint, <code>MUTED</code> on a selected or stepped row.</p>

#### `hint` {#function-hint}

<div class="function-declaration" id="function-hint-1"><pre><code><span class="k">void</span> hint(
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> column,
    std::string_view text) <span class="k">const</span>;</code></pre></div>

<p>Shows <code>text</code> in a tooltip while the pointer rests on cell <code>column</code> (the whole of what the cell cuts with an ellipsis: a skipped pin&#x27;s message): a passive item keyed &quot;hint&quot; under the column, over the cell, after which a widget in the cell takes the pointer again. Nothing for an empty text or past the last column.</p>

#### `icon_text` {#function-icon-text}

<div class="function-declaration" id="function-icon-text-1"><pre><code><span class="k">void</span> icon_text(
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> column,
    std::string_view icon,
    std::string_view text,
    <a href="../tokens.html#symbol-kit-type-role">type_role</a> role = type_role::BODY,
    <a href="../tokens.html#symbol-kit-colour-token">colour_token</a> colour = colour_token::BODY_TEXT) <span class="k">const</span>;</code></pre></div>

<p>An icon (<code>ICON</code>, in <code>MUTED</code>) at the left of cell <code>column</code>, then <code>text</code> <code>GAP_ROW</code> after it. The colours follow <code><a href="#function-text-1">text</a>()</code> except that <code>DIMMED_TEXT</code> dims both icon and name, in <code>MUTED</code> on a selected or stepped row.</p>

#### `pressed` {#function-pressed}

<div class="function-declaration" id="function-pressed-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> pressed() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True in the frame the row was pressed (a selectable table&#x27;s; never while disabled).</p>

#### `reached` {#function-reached}

<div class="function-declaration" id="function-reached-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> reached() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True in the frame the keyboard moved onto the row (the arrows, Page Up and Down, Home, End, Tab): a table whose selection follows the keyboard, as a tree&#x27;s and a grid&#x27;s do, selects it. Never because a window appeared or took the focus and ImGui put the keyboard on its first item. When the keyboard&#x27;s row went, the first Up or Down reaches the row that took its place. A selectable table&#x27;s row only, never while disabled.</p>

#### `runs` {#function-runs}

<div class="function-declaration" id="function-runs-1"><pre><code><span class="k">void</span> runs(
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> column,
    std::span&lt;<span class="k">const</span> <a href="kit-text-run.html">text_run</a>&gt; runs,
    <a href="../tokens.html#symbol-kit-type-role">type_role</a> role = type_role::BODY) <span class="k">const</span>;</code></pre></div>

<p>Runs of text one after another in cell <code>column</code> in one role, from its left edge; the run that reaches the cell&#x27;s end ends in an ellipsis and the rest are not drawn (each run&#x27;s colour follows <code><a href="#function-text-1">text</a>()</code>&#x27;s rules).</p>

#### `text` {#function-text}

<div class="function-declaration" id="function-text-1"><pre><code><span class="k">void</span> text(
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> column,
    std::string_view text,
    <a href="../tokens.html#symbol-kit-type-role">type_role</a> role = type_role::BODY,
    <a href="../tokens.html#symbol-kit-colour-token">colour_token</a> colour = colour_token::BODY_TEXT) <span class="k">const</span>;</code></pre></div>

<p>A text in cell <code>column</code>, centred vertically, aligned as its column, with an ellipsis where it does not fit. On a selected row it takes <code>ACCENT_TEXT</code>; faint turns muted on a stepped fill; disabled, <code>DISABLED_TEXT</code>.</p>

### Private

#### `dimmed_ink` {#function-dimmed-ink}

<div class="function-declaration" id="function-dimmed-ink-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../tokens.html#symbol-kit-colour-token">colour_token</a> dimmed_ink() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `ink` {#function-ink}

<div class="function-declaration" id="function-ink-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../tokens.html#symbol-kit-colour-token">colour_token</a> ink(
    <a href="../tokens.html#symbol-kit-colour-token">colour_token</a> colour) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
