---
kind: struct
---

[Editor](../../../../editor.md) → [User Interface](../../../user-interface.md) → [property_drawer.h](../property-drawer.md)

# ui::property_drawer_registry::field_walk
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::editor::ui` |
| Include File Path | `engine/include/conjure/editor/ui/property_drawer.h` |
| Source File Path | `engine/src/editor/ui/property_drawer.cpp` |
| C++ guides | [The editor](../../guides/index.md), [The workspace UI](../../guides/workspace-ui.md) |

## Syntax

```cpp
struct CONJURE_API field_walk
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">assetKind</code></td><td><code class="signature"><span class="k">const</span> <a href="../property-drawer.html#symbol-ui-asset-kind-fn">asset_kind_fn</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">assetName</code></td><td><code class="signature"><span class="k">const</span> <a href="../property-drawer.html#symbol-ui-asset-name-fn">asset_name_fn</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">entityName</code></td><td><code class="signature"><span class="k">const</span> <a href="../property-drawer.html#symbol-ui-entity-name-fn">entity_name_fn</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">marks</code></td><td><code class="signature"><span class="k">const</span> <a href="ui-property-marks.html">property_marks</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">nameStart</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">path</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">pointer</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">section</code></td><td><code class="signature"><a href="../../kit/containers/kit-property-section.html">kit::property_section</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">valueScope</code></td><td><code class="signature">std::string_view</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `enter_element` {#function-enter-element}

<div class="function-declaration" id="function-enter-element-1"><pre><code>[[<span class="na">nodiscard</span>]] std::pair&lt;usize, <a href="../../../../engine/core/types.html#symbol-usize">usize</a>&gt; enter_element(
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> index);</code></pre></div>

<p>Appends a list element (&quot;[index]&quot;, &quot;/index&quot;) and answers the lengths <code><a href="#function-leave-1">leave</a>()</code> cuts back to.</p>

#### `enter_member` {#function-enter-member}

<div class="function-declaration" id="function-enter-member-1"><pre><code>[[<span class="na">nodiscard</span>]] std::pair&lt;usize, <a href="../../../../engine/core/types.html#symbol-usize">usize</a>&gt; enter_member(
    std::string_view name);</code></pre></div>

<p>Appends a member (&quot;.&quot; + name, &quot;/&quot; + escaped name) and answers the lengths <code><a href="#function-leave-1">leave</a>()</code> cuts back to.</p>

#### `field_name` {#function-field-name}

<div class="function-declaration" id="function-field-name-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string_view field_name() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The name of the value the walk is at, which its row&#x27;s menu copies: the path from <code>nameStart</code> on, in its component when that is the whole base. Valid until the walk moves.</p>

#### `leave` {#function-leave}

<div class="function-declaration" id="function-leave-1"><pre><code><span class="k">void</span> leave(
    std::pair&lt;usize, <a href="../../../../engine/core/types.html#symbol-usize">usize</a>&gt; mark) <span class="k">noexcept</span>;</code></pre></div>

#### `marks_of` {#function-marks-of}

<div class="function-declaration" id="function-marks-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="ui-property-field-marks.html">property_field_marks</a> marks_of(
    <span class="k">const</span> <a href="../../../../engine/core/reflect/field-info/reflect-field-info.html">core::reflect::field_info</a> *field,
    <span class="k">bool</span> container) <span class="k">const</span>;</code></pre></div>

<p>The marks of the field the walk is at (none without the caller&#x27;s marks).</p>

#### `pin_pressed` {#function-pin-pressed}

<div class="function-declaration" id="function-pin-pressed-1"><pre><code><span class="k">void</span> pin_pressed(
    <span class="k">const</span> <a href="../../../../engine/core/reflect/field-info/reflect-field-info.html">core::reflect::field_info</a> *field,
    <span class="k">bool</span> container,
    std::optional&lt;<a href="../../../../engine/core/types.html#symbol-u8">u8</a>&gt; component = std::nullopt) <span class="k">const</span>;</code></pre></div>

<p>Tells the caller the pin of the field the walk is at was pressed (<code>component</code>: the vector component an Alt + left click landed on, nullopt for the whole value).</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
