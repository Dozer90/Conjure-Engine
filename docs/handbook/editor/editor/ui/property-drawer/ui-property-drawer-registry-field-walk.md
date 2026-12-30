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



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">field_walk(
    <a href="../../kit/containers/kit-property-section.html">kit::property_section</a> &amp;target,
    <span class="k">const</span> <a href="ui-property-walk.html">property_walk</a> &amp;walk);</code></td><td>The walk&#x27;s start, as its caller described it.</td></tr>
</tbody>
</table>



## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">assetKind</code></td><td><code class="signature"><span class="k">const</span> <a href="../property-drawer.html#symbol-ui-asset-kind-fn">asset_kind_fn</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">assetName</code></td><td><code class="signature"><span class="k">const</span> <a href="../property-drawer.html#symbol-ui-asset-name-fn">asset_name_fn</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">assetParts</code></td><td><code class="signature"><a href="ui-asset-part-source.html">asset_part_source</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">basePath</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">basePointer</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">emptyItem</code></td><td><code class="signature"><a href="../../../../engine/core/json/value/json-value.html">core::json::value</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">entityName</code></td><td><code class="signature"><span class="k">const</span> <a href="../property-drawer.html#symbol-ui-entity-name-fn">entity_name_fn</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">item</code></td><td><code class="signature"><a href="../../kit/containers/kit-property-list-item.html">kit::<wbr>property_<wbr>list_<wbr>item</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">itemIndex</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">items</code></td><td><code class="signature"><span class="k">const</span> <a href="../../../../engine/core/json/document/json-document.html">core::<wbr>json::<wbr>document</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">listEdit</code></td><td><code class="signature"><a href="ui-property-list-edit.html">property_list_edit</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">listScope</code></td><td><code class="signature">std::string_view</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">marks</code></td><td><code class="signature"><span class="k">const</span> <a href="ui-property-marks.html">property_marks</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">missing<wbr>Objects</code></td><td><code class="signature">std::<wbr>span&lt;<wbr><span class="k">const</span> std::<wbr>string&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">nameStart</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">objects</code></td><td><code class="signature"><a href="ui-object-source.html">object_source</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">path</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">pointer</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">project</code></td><td><code class="signature"><span class="k">const</span> <a href="../../../../engine/engine/project/project-description.html">engine::<wbr>project_<wbr>description</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">section</code></td><td><code class="signature"><a href="../../kit/containers/kit-property-section.html">kit::property_section</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">values</code></td><td><code class="signature"><span class="k">const</span> <a href="ui-property-values.html">property_values</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">valueScope</code></td><td><code class="signature">std::string_view</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `answer_menu` {#function-answer-menu}

<div class="function-declaration" id="function-answer-menu-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="ui-property-drawer-registry-field-walk-menu-answer.html">menu_answer</a> answer_menu(
    <span class="k">const</span> <a href="../property-drawer.html">row_clicks</a> &amp;clicks,
    <span class="k">const</span> <a href="ui-property-field.html">property_field</a> &amp;field,
    <span class="k">const</span> <a href="ui-property-field-marks.html">property_field_marks</a> &amp;fieldMarks,
    <span class="k">const</span> <a href="../../../../engine/core/json/value/json-value.html">core::json::value</a> &amp;value,
    <span class="k">bool</span> readOnly,
    std::span&lt;<span class="k">const</span> <a href="ui-value-form.html">value_form</a>&gt; forms = {},
    std::string_view form = {},
    <span class="k">bool</span> hdr = false) <span class="k">const</span>;</code></pre></div>

<p>Draws the menu of the row the walk is at, does what is chosen there or by a Shift + click, and answers what is left to the row: its pin and its new value. <code>forms</code> are the ones its type has and <code>form</code> the one it shows.</p>

#### `describe_drag` {#function-describe-drag}

<div class="function-declaration" id="function-describe-drag-1"><pre><code><span class="k">void</span> describe_drag(
    <span class="k">const</span> <a href="ui-json-member-info.html">json_member_info</a> &amp;known,
    <span class="k">const</span> <a href="../../../../engine/core/json/value/json-value.html">core::json::value</a> &amp;entry) <span class="k">const</span>;</code></pre></div>

<p>Names the held item at the pointer as its field does.</p>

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

#### `form_key` {#function-form-key}

<div class="function-declaration" id="function-form-key-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string form_key() <span class="k">const</span>;</code></pre></div>

<p>What the form of the walk&#x27;s place is kept for: its form scope and its path below the base, without list indices.</p>

#### `here` {#function-here}

<div class="function-declaration" id="function-here-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="ui-property-field.html">property_field</a> here(
    <span class="k">const</span> <a href="../../../../engine/core/reflect/field-info/reflect-field-info.html">core::reflect::field_info</a> *field,
    <span class="k">bool</span> container) <span class="k">const</span>;</code></pre></div>

<p>The field the walk is at, as its caller sees it.</p>

#### `leave` {#function-leave}

<div class="function-declaration" id="function-leave-1"><pre><code><span class="k">void</span> leave(
    std::pair&lt;usize, <a href="../../../../engine/core/types.html#symbol-usize">usize</a>&gt; mark) <span class="k">noexcept</span>;</code></pre></div>

#### `marks_of` {#function-marks-of}

<div class="function-declaration" id="function-marks-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="ui-property-field-marks.html">property_field_marks</a> marks_of(
    <span class="k">const</span> <a href="../../../../engine/core/reflect/field-info/reflect-field-info.html">core::reflect::field_info</a> *field,
    <span class="k">bool</span> container) <span class="k">const</span>;</code></pre></div>

<p>The marks of the field the walk is at (none without the caller&#x27;s marks).</p>

#### `owns_action` {#function-owns-action}

<div class="function-declaration" id="function-owns-action-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> owns_action(
    <span class="k">const</span> <a href="../../kit/containers/kit-property-row.html">kit::property_row</a> &amp;row,
    <span class="k">bool</span> pressed) <span class="k">const</span>;</code></pre></div>

<p>Keep a list menu or shortcut on the item under the original press.</p>

#### `pin_pressed` {#function-pin-pressed}

<div class="function-declaration" id="function-pin-pressed-1"><pre><code><span class="k">void</span> pin_pressed(
    <span class="k">const</span> <a href="../../../../engine/core/reflect/field-info/reflect-field-info.html">core::reflect::field_info</a> *field,
    <span class="k">bool</span> container,
    std::optional&lt;<a href="../../../../engine/core/types.html#symbol-u8">u8</a>&gt; component = std::nullopt) <span class="k">const</span>;</code></pre></div>

<p>Tells the caller the pin of the field the walk is at was pressed (<code>component</code>: the vector component an Alt + left click landed on, nullopt for the whole value).</p>

#### `reset_value` {#function-reset-value}

<div class="function-declaration" id="function-reset-value-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/json/value/json-value.html">core::json::value</a> reset_value() <span class="k">const</span>;</code></pre></div>

<p>The class default at this path, or the value Add would supply beyond its last item.</p>

#### `resets` {#function-resets}

<div class="function-declaration" id="function-resets-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> resets(
    <span class="k">const</span> <a href="../../../../engine/core/json/value/json-value.html">core::json::value</a> &amp;value,
    <span class="k">bool</span> readOnly) <span class="k">const</span>;</code></pre></div>

<p>True when <code>value</code>, the walk&#x27;s place now, differs from its default and may be edited: Reset to default would change it.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
