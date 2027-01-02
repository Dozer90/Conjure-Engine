---
kind: header
---

[Editor](../../../editor.md) → [User Interface](../../user-interface.md)

# property_drawer.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/ui/property_drawer.h` |
| C++ guides | [The editor](../guides/index.md), [The workspace UI](../guides/workspace-ui.md) |

<p>Property drawers (drawn with the widget kit): one kit field per reflection field kind. The inspector reads a component as JSON, hands each field&#x27;s value to the drawer for its kind inside the property row the registry opens for it (<code><a href="../kit/containers/kit-property-row.html">kit::property_row</a></code>: the status column, the label, the values) and, when the value changed, writes it back through <code>component.set</code>. Modules may replace the drawer of a kind for their own tooling; a drawer draws the value&#x27;s fields with the kit alone, in the row&#x27;s values slot (the kit&#x27;s layout host while the row lives) or on the row&#x27;s value lines (<code>property_row::line</code>).</p>

## Structs

| File | Description |
|---|---|
| [`ui::asset_kind`](property-drawer/ui-asset-kind.md) | What kind of asset a guid names, and whether its file is there: its type&#x27;s registered name (&quot;<code>conjure.audio.clip</code>&quot;; &quot;&quot; for a guid the asset database does not know and for a file no importer reads) and the icon of its kind, a file&#x27;s for those. |
| [`ui::asset_part`](property-drawer/ui-asset-part.md) | An asset inside another one, a mesh of a model: its guid and the name a person knows it by. |
| [`ui::asset_part_source`](property-drawer/ui-asset-part-source.md) | What a slot needs to take one asset out of another that holds several. The caller owns it for as long as it draws: at most one slot has a list open. |
| [`ui::json_member_info`](property-drawer/ui-json-member-info.md) | What the caller of <code>draw_json</code> knows about a member that its value&#x27;s shape does not say. |
| [`ui::object_choice`](property-drawer/ui-object-choice.md) | One object in the current scene. Script fields store the handle, reflected rows the GUID. |
| [`ui::object_source`](property-drawer/ui-object-source.md) | The Inspector owns the open list. Resolve the handle again on delivery so reuse of a row or an entity index cannot silently retarget a link. A closed field only asks about its own value. |
| [`ui::property_draw_context`](property-drawer/ui-property-draw-context.md) | What a drawer receives: the field description (attributes drive limits, steps and units), how the row reads, the marks its fields take and where it draws. The texts must outlive the draw. |
| [`ui::property_drawer_registry::field_walk`](property-drawer/ui-property-drawer-registry-field-walk.md) | Where a path-aware draw is: the path and the pointer of the value being drawn, extended and cut back as the walk goes down and up, and what the caller gave it. |
| [`ui::property_drawer_registry::field_walk::menu_answer`](property-drawer/ui-property-drawer-registry-field-walk-menu-answer.md) | What the menu or a Shift + click of the row did: its pin&#x27;s entry was chosen, and the value to write. |
| [`ui::property_field`](property-drawer/ui-property-field.md) | A field a path-aware <code>draw_object</code> or <code>draw_json</code> draws, as its caller&#x27;s marks see it. The views are valid during the call only. |
| [`ui::property_field_marks`](property-drawer/ui-property-field-marks.md) | What a field&#x27;s row shows during play: its marks (the change dot, the persisted mark of its values, its pin), the pin&#x27;s and the dot&#x27;s tooltips, the menu entry that pins and, for a vector kept in part, the components a pin keeps (bit k: component k shows the persisted mark alone). The texts must outlive the draw. |
| [`ui::property_list_edit`](property-drawer/ui-property-list-edit.md) | A list gesture belongs to one field across consecutive frames. Its snapshot is for comparison only. |
| [`ui::property_marks`](property-drawer/ui-property-marks.md) | What a path-aware draw asks its caller about each field and tells it: the <code><a href="../kit/containers/kit-row-marks.html">row_marks</a></code> of the field&#x27;s row (the inspector&#x27;s pins and change dots during play; they replace the stock drawers&#x27; field hooks) and the press of its pin. Either may be empty: no marks, no pin. |
| [`ui::property_number_range`](property-drawer/ui-property-number-range.md) | Finite limits for edits to a numeric JSON field or to each number in a list. The caller supplies the bounds in the field&#x27;s own units, rounded inwards for integers and to the nearest value for floats. |
| [`ui::property_row_reply`](property-drawer/ui-property-row-reply.md) | What one property row reported: its value changed, its pin was pressed and, for an Alt + left click on one component of a plain vector (see the header comment), which component (nullopt: the whole value). |
| [`ui::property_values`](property-drawer/ui-property-values.md) | What a path-aware draw needs of its caller to reset, paste and reformat the values it draws. What is left empty is not offered. |
| [`ui::property_walk`](property-drawer/ui-property-walk.md) | Where a path-aware draw starts and what it shows around the fields. |
| [`ui::proportion_lock`](property-drawer/ui-proportion-lock.md) | The lock of a scale&#x27;s row: while it is on, an edit of one number scales the others alike, so they keep their proportions. A number that is 0 has none: the others stay as they are when it is edited, and it stays 0 when another one is. |
| [`ui::value_form`](property-drawer/ui-value-form.md) | A form a kind&#x27;s value can be shown and typed in: its name in the user settings, and the menu entry that chooses it. |

## Classes

| File | Description |
|---|---|
| [`ui::property_drawer_registry`](property-drawer/ui-property-drawer-registry.md) |  |

## Type Aliases

### `ui::asset_kind_fn` {#symbol-ui-asset-kind-fn}

```cpp
using asset_kind_fn = std::function<asset_kind(std::string_view guid)>;
```

Finds the kind of the asset a guid names: an asset slot shows its icon, refuses a dragged asset of another type than its field&#x27;s, and warns of a missing one.

### `ui::asset_name_fn` {#symbol-ui-asset-name-fn}

```cpp
using asset_name_fn = std::function<std::optional<std::string>(std::string_view guid)>;
```

Names the asset a reference value points at: its file name for a guid the asset database knows, nullopt for one it does not (the asset slot then shows the guid).

### `ui::draw_fn` {#symbol-ui-draw-fn}

```cpp
using draw_fn = std::function<bool(const property_draw_context &context, core::json::document &value)>;
```

Draws one value with the kit. Returns <code>true</code> when the value changed (a commit, or each frame of a drag); <code>value</code> then holds the new JSON.

### `ui::entity_name_fn` {#symbol-ui-entity-name-fn}

```cpp
using entity_name_fn = std::function<std::optional<std::string>(std::string_view guid)>;
```

Names the entity a reference value points at: its name for a guid that names an entity of the scene, nullopt for one that names none (the reference field then shows its <code>INVALID</code> mark).

### `ui::field_marks_fn` {#symbol-ui-field-marks-fn}

```cpp
using field_marks_fn = std::function<property_field_marks(const property_field &field)>;
```

The marks of the row a path-aware draw opens for a field.

### `ui::field_pin_fn` {#symbol-ui-field-pin-fn}

```cpp
using field_pin_fn = std::function<void(const property_field &field)>;
```

Called in the frame a field&#x27;s pin (on its row or its group) is pressed, its row&#x27;s menu pins or unpins the value, or its row is Alt + clicked: the field&#x27;s <code>component</code> names the vector component that click landed on, nullopt for the whole value.

### `ui::json_member_fn` {#symbol-ui-json-member-fn}

```cpp
using json_member_fn = std::function<json_member_info(std::string_view name)>;
```

Describes the member <code>name</code> of the object <code>draw_json</code> draws (its own members, not those of an object inside it).

## Forward Declarations

### `editor_module_consumer` {#symbol-editor-module-consumer}

```cpp
class editor_module_consumer;
```

### `module_drawer_entry` {#symbol-module-drawer-entry}

```cpp
struct module_drawer_entry;
```

### `project_description` {#symbol-project-description}

```cpp
struct project_description;
```

### `ui::asset_picker` {#symbol-ui-asset-picker}

```cpp
class asset_picker;
```

### `ui::inspector_values` {#symbol-ui-inspector-values}

```cpp
struct inspector_values;
```

### `ui::property_edit` {#symbol-ui-property-edit}

```cpp
struct property_edit;
```

### `ui::row_clicks` {#symbol-ui-row-clicks}

```cpp
struct row_clicks;
```

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-ui::VALUE_FORM_ANGLES"></a><code>ui::VALUE_FORM_ANGLES</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"angles"</span></code> | The forms of a <code>QUAT</code> (<code>property_draw_context::form</code>, <code>property_values::form</code>): its Euler angles in degrees, and its four numbers, X Y Z W. |
| <a id="variable-ui::VALUE_FORM_QUATERNION"></a><code>ui::VALUE_FORM_QUATERNION</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"quaternion"</span></code> |  |

## Functions

### Public

#### `ui::value_lines` {#function-ui-value-lines}

<div class="function-declaration" id="function-ui-value-lines-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/types.html#symbol-u32">u32</a> value_lines( <a href="../../../engine/core/reflect/field-info.html#symbol-reflect-field-kind">core::reflect::field_kind</a> kind, <span class="k">const</span> <a href="../../../engine/core/reflect/field-info/reflect-field-info.html">core::reflect::field_info</a> *field ) <span class="k">noexcept</span>;</code></pre></div>

<p>How many value lines the property row of a kind holds (<code>kit::property_row_props::lines</code>): four for a <code>MAT4</code> (a line per row of the matrix), three for a <code>TRANSFORM</code> (position, rotation, scale), one per flag (a non-zero enumerator) of a flags enumeration, one otherwise.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->

<!-- doc-legacy-anchors:start -->
<a id="constructors"></a>
<a id="constructors-and-destructors"></a>
<a id="declaration-summaries"></a>
<a id="dependencies"></a>
<a id="direct-header-dependencies"></a>
<a id="draw_fn"></a>
<a id="extension-points"></a>
<a id="internals-and-algorithms"></a>
<a id="other-declarations"></a>
<a id="property_draw_context"></a>
<a id="property_draw_contextfield"></a>
<a id="property_draw_contextlabel"></a>
<a id="property_draw_contextreadonly"></a>
<a id="property_drawer_registry"></a>
<a id="property_drawer_registrydraw"></a>
<a id="property_drawer_registrydraw_json"></a>
<a id="property_drawer_registrydraw_object"></a>
<a id="property_drawer_registrydrawer"></a>
<a id="property_drawer_registryinstall_defaults"></a>
<a id="property_drawer_registrymdrawers"></a>
<a id="property_drawer_registrymfallback"></a>
<a id="property_drawer_registryoperator"></a>
<a id="property_drawer_registryproperty_drawer_registry"></a>
<a id="property_drawer_registryproperty_drawer_registry_1"></a>
<a id="property_drawer_registryset"></a>
<a id="structs-and-types"></a>
<a id="symbol-ui-value-form"></a>
<a id="tests"></a>
<a id="threading-model"></a>
<a id="uidraw_fn"></a>
<a id="uiproperty_draw_context"></a>
<a id="uiproperty_draw_contextfield"></a>
<a id="uiproperty_draw_contextlabel"></a>
<a id="uiproperty_draw_contextreadonly"></a>
<a id="uiproperty_drawer_registry"></a>
<a id="uiproperty_drawer_registrydraw"></a>
<a id="uiproperty_drawer_registrydraw_json"></a>
<a id="uiproperty_drawer_registrydraw_object"></a>
<a id="uiproperty_drawer_registrydrawer"></a>
<a id="uiproperty_drawer_registryinstall_defaults"></a>
<a id="uiproperty_drawer_registrymdrawers"></a>
<a id="uiproperty_drawer_registrymfallback"></a>
<a id="uiproperty_drawer_registryoperator"></a>
<a id="uiproperty_drawer_registryproperty_drawer_registry"></a>
<a id="uiproperty_drawer_registryproperty_drawer_registry_1"></a>
<a id="uiproperty_drawer_registryset"></a>
<a id="variables-and-properties"></a>
<!-- doc-legacy-anchors:end -->
