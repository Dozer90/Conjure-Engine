---
kind: class
---

[Editor](../../../../editor.md) → [User Interface](../../../user-interface.md) → [property_drawer.h](../property-drawer.md)

# ui::property_drawer_registry
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::ui` |
| Include File Path | `engine/include/conjure/editor/ui/property_drawer.h` |
| Source File Path | `engine/src/editor/ui/property_drawer.cpp` |
| C++ guides | [The editor](../../guides/index.md), [The workspace UI](../../guides/workspace-ui.md) |

## Syntax

```cpp
class CONJURE_API property_drawer_registry
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">property_drawer_registry();</code></td><td>Installs the built-in drawers for every kind.</td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Additional constructor overloads have been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~property_drawer_registry();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mDrawers</code></td><td><code class="signature"><a href="../property-drawer.html#symbol-ui-draw-fn">draw_<wbr>fn</a>[<span class="na">static_<wbr>cast</span>&lt;<wbr><a href="../../../../engine/core/types.html#symbol-usize">usize</a>&gt;(core::<wbr>reflect::<wbr>field_<wbr>kind::<wbr>COUNT)]</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFallback</code></td><td><code class="signature"><a href="../property-drawer.html#symbol-ui-draw-fn">draw_fn</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mInstalled</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Module<wbr>Drawers</code></td><td><code class="signature"><span class="k">const</span> <a href="../../editor-module-consumer/editor-module-consumer.html">editor_<wbr>module_<wbr>consumer</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mReplaced</code></td><td><code class="signature"><span class="k">bool</span>[<span class="na">static_<wbr>cast</span>&lt;<wbr><a href="../../../../engine/core/types.html#symbol-usize">usize</a>&gt;(core::<wbr>reflect::<wbr>field_<wbr>kind::<wbr>COUNT)]</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `draw` {#function-draw}

<div class="function-declaration" id="function-draw-1"><pre><code><span class="k">bool</span> draw(
    <a href="../../../../engine/core/reflect/field-info.html#symbol-reflect-field-kind">core::reflect::field_kind</a> kind,
    <span class="k">const</span> <a href="ui-property-draw-context.html">property_draw_context</a> &amp;context,
    <a href="../../../../engine/core/json/document/json-document.html">core::json::document</a> &amp;value) <span class="k">const</span>;</code></pre></div>

<p>Draws a value with the drawer of its kind, where <code>context</code> says (its row, or the layout position). Returns <code>true</code> when it changed.</p>

#### `draw_json` {#function-draw-json}

<div class="function-declaration" id="function-draw-json-1"><pre><code><span class="k">bool</span> draw_json(
    std::string_view label,
    <a href="../../../../engine/core/json/document/json-document.html">core::json::document</a> &amp;value,
    <span class="k">bool</span> readOnly,
    <a href="../../kit/containers/kit-property-section.html">kit::property_section</a> &amp;section,
    <span class="k">const</span> <a href="ui-property-walk.html">property_walk</a> &amp;walk = {}) <span class="k">const</span>;</code></pre></div>

<p>Draws an unreflected JSON value (script fields, unknown components) into an open section: an object&#x27;s members and a list&#x27;s elements a row each (a bool, a number, a string or a list of two to four numbers, drawn as the kind it reads as) or a group (an object, any other list), keyed and marked as <code>draw_object</code> does; <code>value</code> itself is not marked. A value that is not an object or a list is one row labelled <code>label</code>.</p>

#### `draw_object` {#function-draw-object}

<div class="function-declaration" id="function-draw-object-1"><pre><code><span class="k">bool</span> draw_object(
    <span class="k">const</span> <a href="../../../../engine/core/reflect/type-info/reflect-type-info.html">core::reflect::type_info</a> &amp;type,
    <a href="../../../../engine/core/json/document/json-document.html">core::json::document</a> &amp;object,
    <span class="k">bool</span> readOnly,
    <a href="../../kit/containers/kit-property-section.html">kit::property_section</a> &amp;section,
    <span class="k">const</span> <a href="ui-property-walk.html">property_walk</a> &amp;walk = {}) <span class="k">const</span>;</code></pre></div>

<p>Draws a whole reflected object into an open section: a row per field of the description (a Post Process Volume setting and its tick share the value&#x27;s row and menu), a nested struct or a list as a group of rows, a list&#x27;s elements as rows (or groups, for structs) labelled by their index; a struct (a member or an element) of a type a module draws (<code>set_module_drawers</code>) is one row drawn by the module&#x27;s callback. Every row and group is keyed by its JSON pointer (<code>walk.basePointer</code>, then &quot;/name&quot; and &quot;/index&quot;) and has the marks <code>walk.marks</code> gives it for its property path (<code>walk.basePath</code>, then &quot;.name&quot; and &quot;[index]&quot;); hidden fields are neither drawn nor marked. Its tooltip is the field&#x27;s help (the built-in text, else the field&#x27;s tooltip attribute; a list&#x27;s elements show the list&#x27;s), and a right click offers to copy the field&#x27;s name in the component (&quot;<code>cameraData.nearPlane</code>&quot;). Returns <code>true</code> when any field changed; <code>object</code> is updated in place. A float member <code>object</code> does not hold is drawn as 0; it is NaN only where <code>object</code> holds <code>null</code>.</p>

#### `draw_row` {#function-draw-row}

<div class="function-declaration" id="function-draw-row-1"><pre><code><a href="ui-property-row-reply.html">property_row_reply</a> draw_row(
    <a href="../../kit/containers/kit-property-section.html">kit::property_section</a> &amp;section,
    std::string_view key,
    <a href="../../../../engine/core/reflect/field-info.html#symbol-reflect-field-kind">core::reflect::field_kind</a> kind,
    <span class="k">const</span> <a href="ui-property-draw-context.html">property_draw_context</a> &amp;context,
    <a href="../../../../engine/core/json/document/json-document.html">core::json::document</a> &amp;value,
    <span class="k">const</span> <a href="ui-property-field-marks.html">property_field_marks</a> &amp;marks = {},
    std::string_view valueScope = {}) <span class="k">const</span>;</code></pre></div>

<p>One property on the section&#x27;s next line: a <code><a href="../../kit/containers/kit-property-row.html">kit::property_row</a></code> keyed <code>key</code> (unique in the section; never starting with &#x27;#&#x27;, which the kit&#x27;s own scopes use) with the context&#x27;s label, its help as its hint, a context menu copying its name, <code>value_lines(kind)</code> lines, read only as the context says and the given marks, and the drawer of <code>kind</code> drawing the value in it, its fields&#x27; ids under <code>valueScope</code> when it is not empty (the row&#x27;s own id, its groups&#x27; open state and its pin are the same whatever the scope: an entity&#x27;s fields are its own while what the rows show is shared). An Alt + left click on one component of a plain vector reports it in <code>pinComponent</code>. The section must be open.</p>

#### `drawer` {#function-drawer}

<div class="function-declaration" id="function-drawer-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../property-drawer.html#symbol-ui-draw-fn">draw_fn</a> &amp;drawer(
    <a href="../../../../engine/core/reflect/field-info.html#symbol-reflect-field-kind">core::reflect::field_kind</a> kind) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The drawer for a kind (the fallback for <code>COUNT</code>: the value in short, read only).</p>

#### `module_drawers` {#function-module-drawers}

<div class="function-declaration" id="function-module-drawers-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../../editor-module-consumer/editor-module-consumer.html">editor_module_consumer</a> *module_drawers() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The consumer <code><a href="#function-set-module-drawers-1">set_module_drawers</a>()</code> gave; <code>nullptr</code> for none.</p>

#### `set` {#function-set}

<div class="function-declaration" id="function-set-1"><pre><code><span class="k">void</span> set(
    <a href="../../../../engine/core/reflect/field-info.html#symbol-reflect-field-kind">core::reflect::field_kind</a> kind,
    <a href="../property-drawer.html#symbol-ui-draw-fn">draw_fn</a> drawer);</code></pre></div>

<p>Replaces the drawer of a kind (an empty function restores the built-in one). A replaced vector drawer&#x27;s row pins its value whole: its components&#x27; places are its own.</p>

#### `set_module_drawers` {#function-set-module-drawers}

<div class="function-declaration" id="function-set-module-drawers-1"><pre><code><span class="k">void</span> set_module_drawers(
    <span class="k">const</span> <a href="../../editor-module-consumer/editor-module-consumer.html">editor_module_consumer</a> *consumer) <span class="k">noexcept</span>;</code></pre></div>

<p>The module consumer whose attached modules&#x27; drawers (<code><a href="../../kit-panel-desc/kit-drawer-desc.html">kit_drawer_desc</a></code>) draw the values of their types in <code>draw_object</code>; <code>nullptr</code> (the default) for none. The consumer must outlive every draw that follows; its entries are looked up per draw, so a module that came or went between frames is seen at once.</p>

### Private

#### `draw_elements` {#function-draw-elements}

<div class="function-declaration" id="function-draw-elements-1"><pre><code><span class="k">bool</span> draw_elements(
    <span class="k">const</span> <a href="../../../../engine/core/reflect/field-info/reflect-field-info.html">core::reflect::field_info</a> &amp;field,
    <span class="k">const</span> <a href="ui-property-draw-context.html">property_draw_context</a> &amp;context,
    <a href="../../../../engine/core/json/document/json-document.html">core::json::document</a> &amp;list,
    <a href="ui-property-drawer-registry-field-walk.html">field_walk</a> &amp;walk) <span class="k">const</span>;</code></pre></div>

#### `draw_fields` {#function-draw-fields}

<div class="function-declaration" id="function-draw-fields-1"><pre><code><span class="k">bool</span> draw_fields(
    <span class="k">const</span> <a href="../../../../engine/core/reflect/type-info/reflect-type-info.html">core::reflect::type_info</a> &amp;type,
    <a href="../../../../engine/core/json/document/json-document.html">core::json::document</a> &amp;object,
    <span class="k">bool</span> readOnly,
    <a href="ui-property-drawer-registry-field-walk.html">field_walk</a> &amp;walk) <span class="k">const</span>;</code></pre></div>

#### `draw_group` {#function-draw-group}

<div class="function-declaration" id="function-draw-group-1"><pre><code><span class="k">bool</span> draw_group(
    <span class="k">const</span> <a href="../../../../engine/core/reflect/field-info/reflect-field-info.html">core::reflect::field_info</a> *field,
    <a href="../../kit/containers/kit-property-group-props.html">kit::property_group_props</a> props,
    <a href="../../../../engine/core/json/document/json-document.html">core::json::document</a> &amp;value,
    <span class="k">bool</span> readOnly,
    <a href="ui-property-drawer-registry-field-walk.html">field_walk</a> &amp;walk,
    <span class="k">const</span> std::function&lt;<span class="k">bool</span>()&gt; &amp;body,
    <span class="k">const</span> <a href="ui-json-member-info.html">json_member_info</a> *list = nullptr) <span class="k">const</span>;</code></pre></div>

<p>The group of rows of the container the walk is at, with its marks, its pin and its menu: <code>body</code> draws the rows while it is open and answers whether they changed <code>value</code>. True when <code>value</code> changed.</p>

#### `draw_json_members` {#function-draw-json-members}

<div class="function-declaration" id="function-draw-json-members-1"><pre><code><span class="k">bool</span> draw_json_members(
    std::string_view label,
    <a href="../../../../engine/core/json/document/json-document.html">core::json::document</a> &amp;value,
    <span class="k">const</span> <a href="ui-json-member-info.html">json_member_info</a> &amp;known,
    <a href="ui-property-drawer-registry-field-walk.html">field_walk</a> &amp;walk,
    <span class="k">const</span> <a href="../property-drawer.html#symbol-ui-json-member-fn">json_member_fn</a> *member = nullptr) <span class="k">const</span>;</code></pre></div>

#### `draw_json_value` {#function-draw-json-value}

<div class="function-declaration" id="function-draw-json-value-1"><pre><code><span class="k">bool</span> draw_json_value(
    std::string_view label,
    <a href="../../../../engine/core/json/document/json-document.html">core::json::document</a> &amp;value,
    <span class="k">const</span> <a href="ui-json-member-info.html">json_member_info</a> &amp;known,
    <a href="ui-property-drawer-registry-field-walk.html">field_walk</a> &amp;walk,
    std::string_view listLabel = {}) <span class="k">const</span>;</code></pre></div>

#### `draw_leaf` {#function-draw-leaf}

<div class="function-declaration" id="function-draw-leaf-1"><pre><code><span class="k">bool</span> draw_leaf(
    <a href="../../../../engine/core/reflect/field-info.html#symbol-reflect-field-kind">core::reflect::field_kind</a> kind,
    <a href="ui-property-draw-context.html">property_draw_context</a> context,
    <a href="../../../../engine/core/json/document/json-document.html">core::json::document</a> &amp;value,
    <a href="ui-property-drawer-registry-field-walk.html">field_walk</a> &amp;walk,
    <span class="k">const</span> <a href="../../../../engine/core/reflect/field-info/reflect-field-info.html">core::reflect::field_info</a> *field,
    <span class="k">const</span> <a href="../../editor-module-consumer/module-drawer-entry.html">module_drawer_entry</a> *module = nullptr) <span class="k">const</span>;</code></pre></div>

#### `draw_list` {#function-draw-list}

<div class="function-declaration" id="function-draw-list-1"><pre><code><span class="k">bool</span> draw_list(
    <a href="../../kit/containers/kit-property-group.html">kit::property_group</a> &amp;group,
    <span class="k">const</span> <a href="ui-json-member-info.html">json_member_info</a> &amp;known,
    std::string_view label,
    <a href="../../../../engine/core/json/document/json-document.html">core::json::document</a> &amp;value,
    <a href="ui-property-drawer-registry-field-walk.html">field_walk</a> &amp;walk) <span class="k">const</span>;</code></pre></div>

#### `draw_row_with` {#function-draw-row-with}

<div class="function-declaration" id="function-draw-row-with-1"><pre><code><a href="ui-property-row-reply.html">property_row_reply</a> draw_row_with(
    <a href="../../kit/containers/kit-property-section.html">kit::property_section</a> &amp;section,
    std::string_view key,
    <a href="../../../../engine/core/reflect/field-info.html#symbol-reflect-field-kind">core::reflect::field_kind</a> kind,
    <span class="k">const</span> <a href="ui-property-draw-context.html">property_draw_context</a> &amp;context,
    <a href="../../../../engine/core/json/document/json-document.html">core::json::document</a> &amp;value,
    <span class="k">const</span> <a href="ui-property-field-marks.html">property_field_marks</a> &amp;marks,
    std::string_view valueScope,
    <span class="k">const</span> <a href="../../editor-module-consumer/module-drawer-entry.html">module_drawer_entry</a> *module,
    <span class="k">const</span> <a href="ui-property-drawer-registry-field-walk.html">field_walk</a> *walk) <span class="k">const</span>;</code></pre></div>

<p><code>draw_row</code> with the value drawn by <code>module</code> (a module&#x27;s drawer) when it is not <code>null</code>, else by the drawer of <code>kind</code>. <code>walk</code> is at the value, for its menu; without one the row has none.</p>

#### `draw_skylight_rows` {#function-draw-skylight-rows}

<div class="function-declaration" id="function-draw-skylight-rows-1"><pre><code><span class="k">bool</span> draw_skylight_rows(
    <span class="k">const</span> <a href="../../../../engine/core/reflect/type-info/reflect-type-info.html">core::reflect::type_info</a> &amp;type,
    <a href="../../../../engine/core/json/document/json-document.html">core::json::document</a> &amp;object,
    <span class="k">bool</span> readOnly,
    <a href="ui-property-drawer-registry-field-walk.html">field_walk</a> &amp;walk) <span class="k">const</span>;</code></pre></div>

#### `draw_volume_rows` {#function-draw-volume-rows}

<div class="function-declaration" id="function-draw-volume-rows-1"><pre><code><span class="k">bool</span> draw_volume_rows(
    <span class="k">const</span> <a href="../../../../engine/core/reflect/type-info/reflect-type-info.html">core::reflect::type_info</a> &amp;type,
    <a href="../../../../engine/core/json/document/json-document.html">core::json::document</a> &amp;object,
    <span class="k">bool</span> readOnly,
    <a href="ui-property-drawer-registry-field-walk.html">field_walk</a> &amp;walk) <span class="k">const</span>;</code></pre></div>

#### `install_defaults` {#function-install-defaults}

<div class="function-declaration" id="function-install-defaults-1"><pre><code><span class="k">void</span> install_defaults();</code></pre></div>

#### `module_drawer_of` {#function-module-drawer-of}

<div class="function-declaration" id="function-module-drawer-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../../editor-module-consumer/module-drawer-entry.html">module_drawer_entry</a> *module_drawer_of(
    <span class="k">const</span> <a href="../../../../engine/core/reflect/type-info/reflect-type-info.html">core::reflect::type_info</a> *type) <span class="k">const</span>;</code></pre></div>

<p>The drawer an attached module gives the type; <code>nullptr</code> without the consumer, a type or such a module.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
