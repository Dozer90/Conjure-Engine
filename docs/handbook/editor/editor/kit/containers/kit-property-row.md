---
kind: class
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [containers.h](../containers.md)

# kit::property_row
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/containers.h` |
| Source File Path | `engine/src/editor/kit/containers.cpp` |
| C++ guides | [The editor](../../guides/index.md), [The widget kit](../../guides/widget-kit.md) |

## Syntax

```cpp
class CONJURE_API property_row final : public layout_host
```

## Inheritance Hierarchy


[`kit::layout_host`](../widget/kit-layout-host.md) → `kit::property_row`

## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">property_row(
    <a href="kit-property-section.html">property_section</a> &amp;section,
    std::string_view key,
    <span class="k">const</span> <a href="kit-property-row-props.html">property_row_props</a> &amp;props);</code></td><td>Submits the row on the section&#x27;s next line (the section must be open; a row inside another asserts) and makes it the layout host.</td></tr>
</tbody>
</table>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~property_row() <span class="k">override</span>;</code></td><td>Gives the layout host back to the section.</td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mAltPinAt</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr><a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::<wbr>vec2</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mBounds</code></td><td><code class="signature"><a href="../layout/kit-rect.html">rect</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mCursor</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFieldMarks</code></td><td><code class="signature"><a href="../widget.html#symbol-kit-field-mark-flags">field_mark_flags</a></code></td><td><code class="signature">field_<wbr>mark_<wbr>flags::<wbr>NONE</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLineHeight</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Paste<wbr>Requested</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPinPressed</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPlaced</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Previous<wbr>Host</code></td><td><code class="signature"><a href="../widget/kit-layout-host.html">layout_host</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSection</code></td><td><code class="signature"><a href="kit-property-section.html">property_section</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSlots</code></td><td><code class="signature"><a href="kit-property-row-slots.html">property_row_slots</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mValueClicks</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `alt_pin_at` {#function-alt-pin-at}

<div class="function-declaration" id="function-alt-pin-at-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a>&gt; alt_pin_at() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Where the Alt + left click that pinned the row landed this frame, in screen pixels (a vector&#x27;s component is found from it); nullopt in every other frame, and for a press of the status pin.</p>

#### `bounds` {#function-bounds}

<div class="function-declaration" id="function-bounds-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../layout/kit-rect.html">rect</a> &amp;bounds() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The whole row (every value line).</p>

#### `copy_requested` {#function-copy-requested}

<div class="function-declaration" id="function-copy-requested-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> copy_requested() <span class="k">const</span>;</code></pre></div>

<p>True in the frame a right click with Shift held asks to copy the row&#x27;s value (<code>valueClicks</code>): where <code><a href="#function-menu-requested-1">menu_requested</a>()</code> would report it without Shift, but not in the field being typed in, which keeps the menu. Ask after the row&#x27;s values are submitted.</p>

#### `field_marks` {#function-field-marks}

<div class="function-declaration" id="function-field-marks-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../widget.html#symbol-kit-field-mark-flags">field_mark_flags</a> field_marks() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The marks the row&#x27;s fields take: <code>PERSISTED</code> when <code>marks.persisted</code>, <code>READ_ONLY</code> for a read-only row, <code>MIXED</code> for a mixed one. Pass them in the fields&#x27; props (or with others: marks | <code>INVALID</code>).</p>

#### `line` {#function-line}

<div class="function-declaration" id="function-line-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../layout/kit-rect.html">rect</a> line(
    <a href="../../../../engine/core/types.html#symbol-u32">u32</a> index) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The values&#x27; slot of value line <code>index</code> (<code>ROW</code> tall); the last line for an index past the end.</p>

#### `menu_requested` {#function-menu-requested}

<div class="function-declaration" id="function-menu-requested-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> menu_requested() <span class="k">const</span>;</code></pre></div>

<p>True in the frame the right button is released over the row (its label and its values, the indent of a row in a group too, but not the status column) after it went down there too, with no item active but a text being typed and nothing opened over the row by a value of it: open the row&#x27;s context menu (<code>open_popup()</code> and a <code><a href="../popups/kit-context-menu.html">context_menu</a></code> of the same key whose target is <code>NONE</code>), which ends the typing as a click elsewhere does. Ask after the row&#x27;s values are submitted, so a value with a menu of its own keeps the click. With <code>property_row_props::valueClicks</code> a click with Shift held is <code><a href="#function-copy-requested-1">copy_requested</a>()</code> instead.</p>

#### `note` {#function-note}

<div class="function-declaration" id="function-note-1"><pre><code><span class="k">void</span> note(
    std::string_view text,
    <a href="../tokens.html#symbol-kit-colour-token">colour_token</a> colour = colour_token::FAINT);</code></pre></div>

<p>An inline note after the values placed so far (&quot;changed by play&quot;): <code>CAPTION</code> in <code>colour</code>, in the rest of the first value line, ellipsised.</p>

#### `paste_requested` {#function-paste-requested}

<div class="function-declaration" id="function-paste-requested-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> paste_requested() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True in the frame the left button is released over the row, right of its status column, after it went down there with Shift alone held and did not move past the drag threshold (<code>valueClicks</code>): paste over the row&#x27;s value. No value acts on such a click, but a drag from a number field scrubs it as ever. Never for a press in the field being typed in, nor in a disabled scope.</p>

#### `pin_pressed` {#function-pin-pressed}

<div class="function-declaration" id="function-pin-pressed-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> pin_pressed() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True in the frame the row&#x27;s status pin was pressed (never while covered) or the row was Alt + clicked while pinnable.</p>

#### `place` {#function-place}

<div class="function-declaration" id="function-place-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../layout/kit-rect.html">rect</a> place(
    <span class="k">const</span> <a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;size) <span class="k">override</span>;</code></pre></div>

<p>The next value&#x27;s rectangle on the first value line: after <code>GAP_ROW</code> (from the second value on), <code>size.x</code> wide (0: the rest of the line), <code>size.y</code> tall centred on the line.</p>

#### `slots` {#function-slots}

<div class="function-declaration" id="function-slots-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="kit-property-row-slots.html">property_row_slots</a> &amp;slots() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The row&#x27;s slots.</p>

#### `values` {#function-values}

<div class="function-declaration" id="function-values-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../layout/kit-rect.html">rect</a> &amp;values() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The values&#x27; slot across every line.</p>

### Private

#### `right_clicked` {#function-right-clicked}

<div class="function-declaration" id="function-right-clicked-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> right_clicked() <span class="k">const</span>;</code></pre></div>

<p>The right click <code><a href="#function-menu-requested-1">menu_requested</a>()</code> and <code><a href="#function-copy-requested-1">copy_requested</a>()</code> share.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
