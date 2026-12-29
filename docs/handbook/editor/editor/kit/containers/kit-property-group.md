---
kind: class
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [containers.h](../containers.md)

# kit::property_group
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/containers.h` |
| Source File Path | `engine/src/editor/kit/containers.cpp` |
| C++ guides | [The editor](../../guides/index.md), [The widget kit](../../guides/widget-kit.md) |

## Syntax

```cpp
class CONJURE_API property_group final
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">property_group(
    <a href="kit-property-section.html">property_section</a> &amp;section,
    std::string_view key,
    <span class="k">const</span> <a href="kit-property-group-props.html">property_group_props</a> &amp;props);</code></td><td>Submits the group&#x27;s row on the section&#x27;s next line (the section must be open).</td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Additional constructor overloads have been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~property_group();</code></td><td>Ends the group: what follows is one depth out again.</td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mAddArea</code></td><td><code class="signature"><a href="../layout/kit-rect.html">rect</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mAdded</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mAltPinAt</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr><a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::<wbr>vec2</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Copy<wbr>Requested</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mCount</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mHeader</code></td><td><code class="signature"><a href="../layout/kit-rect.html">rect</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mIndents</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mListTop</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Menu<wbr>Requested</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mOpen</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Paste<wbr>Requested</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPinPressed</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSection</code></td><td><code class="signature"><a href="kit-property-section.html">property_section</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mStride</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `added` {#function-added}

<div class="function-declaration" id="function-added-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> added() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Whether the user pressed Add.</p>

#### `alt_pin_at` {#function-alt-pin-at}

<div class="function-declaration" id="function-alt-pin-at-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a>&gt; alt_pin_at() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Where the Alt + left click that pinned the group landed this frame, in screen pixels; nullopt in every other frame, and for a press of the status pin.</p>

#### `carry` {#function-carry}

<div class="function-declaration" id="function-carry-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="../../../../engine/core/types.html#symbol-usize">usize</a>&gt; carry(
    <a href="../../../../engine/core/types.html#symbol-u32">u32</a> &amp;grip,
    std::string_view title,
    std::string_view icon) <span class="k">const</span>;</code></pre></div>

<p>Carry the grabbed row, scrolling at the edges. On release return the insertion boundary in the original list, from zero through count. Clear <code>grip</code> when cancelled or released.</p>

#### `copy_requested` {#function-copy-requested}

<div class="function-declaration" id="function-copy-requested-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> copy_requested() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p><code>property_row::copy_requested()</code> for the whole group.</p>

#### `header` {#function-header}

<div class="function-declaration" id="function-header-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../layout/kit-rect.html">rect</a> &amp;header() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The group&#x27;s heading, including when collapsed, for drops that add an element.</p>

#### `keep_list_edit` {#function-keep-list-edit}

<div class="function-declaration" id="function-keep-list-edit-1"><pre><code><span class="k">void</span> keep_list_edit(
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> index);</code></pre></div>

<p>Keep this row submitted while editing and through collection of its final text.</p>

#### `list_rows` {#function-list-rows}

<div class="function-declaration" id="function-list-rows-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="kit-property-list-range.html">property_list_range</a> list_rows(
    std::string_view key,
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> count,
    <a href="../../../../engine/core/types.html#symbol-u32">u32</a> lines,
    <span class="k">bool</span> focusLast);</code></pre></div>

<p>Reserve the space for the whole list and return the visible and editing rows. Each item takes <code>lines</code> value lines. A new last item or a pending reveal scrolls into view before its editor takes focus.</p>

#### `menu_requested` {#function-menu-requested}

<div class="function-declaration" id="function-menu-requested-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> menu_requested() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True in the frame the right button is released over the group&#x27;s row, right of its status column, after it went down there too, with no item active but a text being typed: open the group&#x27;s context menu, as a <code><a href="kit-property-row.html">property_row</a></code>&#x27;s. Never of a disabled group.</p>

#### `open` {#function-open}

<div class="function-declaration" id="function-open-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> open() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while the group is open: submit its rows then.</p>

#### `over_add` {#function-over-add}

<div class="function-declaration" id="function-over-add-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> over_add() <span class="k">const</span>;</code></pre></div>

<p>True while the pointer is over the visible part of Add during a drop.</p>

#### `paste_requested` {#function-paste-requested}

<div class="function-declaration" id="function-paste-requested-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> paste_requested() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p><code>property_row::paste_requested()</code> for the whole group; the click does not open or close it.</p>

#### `pin_pressed` {#function-pin-pressed}

<div class="function-declaration" id="function-pin-pressed-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> pin_pressed() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True in the frame the group&#x27;s status pin was pressed (never while covered) or the group&#x27;s row was Alt + clicked while pinnable.</p>

#### `place_list_row` {#function-place-list-row}

<div class="function-declaration" id="function-place-list-row-1"><pre><code><span class="k">void</span> place_list_row(
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> index);</code></pre></div>

<p>Position a list row in its own slot, even when it is outside the visible range.</p>

#### `take_add_drop` {#function-take-add-drop}

<div class="function-declaration" id="function-take-add-drop-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> take_add_drop() <span class="k">const</span>;</code></pre></div>

<p>For an accepted drag over Add, show its outline while held and take the drop on release. Call after <code><a href="#function-over-add-1">over_add</a>()</code> and the caller&#x27;s type and availability checks.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
