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
<tr><td>private</td><td><code class="signature">mAltPinAt</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr><a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::<wbr>vec2</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Copy<wbr>Requested</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mHeader</code></td><td><code class="signature"><a href="../layout/kit-rect.html">rect</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mIndents</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Menu<wbr>Requested</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mOpen</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Paste<wbr>Requested</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPinPressed</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSection</code></td><td><code class="signature"><a href="kit-property-section.html">property_section</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `alt_pin_at` {#function-alt-pin-at}

<div class="function-declaration" id="function-alt-pin-at-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a>&gt; alt_pin_at() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Where the Alt + left click that pinned the group landed this frame, in screen pixels; nullopt in every other frame, and for a press of the status pin.</p>

#### `copy_requested` {#function-copy-requested}

<div class="function-declaration" id="function-copy-requested-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> copy_requested() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p><code>property_row::copy_requested()</code> for the whole group.</p>

#### `header` {#function-header}

<div class="function-declaration" id="function-header-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../layout/kit-rect.html">rect</a> &amp;header() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The group&#x27;s heading, including when collapsed, for drops that add an element.</p>

#### `menu_requested` {#function-menu-requested}

<div class="function-declaration" id="function-menu-requested-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> menu_requested() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True in the frame the right button is released over the group&#x27;s row, right of its status column, after it went down there too, with no item active but a text being typed: open the group&#x27;s context menu, as a <code><a href="kit-property-row.html">property_row</a></code>&#x27;s. Never of a disabled group.</p>

#### `open` {#function-open}

<div class="function-declaration" id="function-open-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> open() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while the group is open: submit its rows then.</p>

#### `paste_requested` {#function-paste-requested}

<div class="function-declaration" id="function-paste-requested-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> paste_requested() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p><code>property_row::paste_requested()</code> for the whole group; the click does not open or close it.</p>

#### `pin_pressed` {#function-pin-pressed}

<div class="function-declaration" id="function-pin-pressed-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> pin_pressed() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True in the frame the group&#x27;s status pin was pressed (never while covered) or the group&#x27;s row was Alt + clicked while pinnable.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
