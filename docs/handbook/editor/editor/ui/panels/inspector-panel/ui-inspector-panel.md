---
kind: class
---

[Editor](../../../../../editor.md) → [User Interface](../../../../user-interface.md) → [inspector_panel.h](../inspector-panel.md)

# ui::inspector_panel
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::ui` |
| Include File Path | `engine/include/conjure/editor/ui/panels/inspector_panel.h` |
| Source File Path | `engine/src/editor/ui/panels/inspector_panel.cpp` |
| C++ guides | [The editor](../../../guides/index.md), [The workspace UI](../../../guides/workspace-ui.md) |

## Syntax

```cpp
class CONJURE_API inspector_panel final : public editor_panel
```

## Inheritance Hierarchy


[`ui::editor_panel`](../../editor-panel/ui-editor-panel.md) → `ui::inspector_panel`

## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">explicit</span> inspector_panel(
    <span class="k">const</span> <a href="../../property-drawer/ui-property-drawer-registry.html">property_drawer_registry</a> &amp;drawers);</code></td><td></td></tr>
</tbody>
</table>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~inspector_panel() <span class="k">override</span>;</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">ADD_<wbr>COMPONENT_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"add_component"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">ADD_<wbr>COMPONENT_<wbr>MENU_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"add_<wbr>component_<wbr>menu"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">ADD_<wbr>FILTER_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"filter"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">ADVANCED_<wbr>ITEM</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"Advanced"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">APPLY_<wbr>PREFAB_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"prefab_apply"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">CHANGES_<wbr>PREFAB_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"prefab_changes"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">COMPONENT_<wbr>MENU_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"component_menu"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">COPY_<wbr>JSON_<wbr>ITEM</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"Copy as JSON"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">ENABLED_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"enabled"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">ENTITY_<wbr>BLOCK_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"#entity"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">ENTITY_<wbr>PIN_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"entity_pin"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">ENTITY_<wbr>PIN_<wbr>MENU_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"entity_<wbr>pin_<wbr>menu"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">ENTITY_<wbr>SECTION_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"#entity_<wbr>section"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">GRID_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"inspector"</span></code></td><td>The kit keys of the panel&#x27;s parts, as the frame record lists them: the grid (its id scope holds every section, keyed by its component&#x27;s registered name, a script entry by <code>section_key()</code>), the entity block and its controls, the settings button and its menu, the Entity section and its Layer and Guid rows (the entity&#x27;s own components in Advanced are groups keyed by their registered names), a section&#x27;s context menu (in the section&#x27;s id scope) and Add component with its menu and filter. A field&#x27;s row is keyed by its JSON pointer in its component (&quot;/position&quot;).</td></tr>
<tr><td>public</td><td><code class="signature">GUID_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"guid"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">LAYER_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"layer"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">LOCATE_<wbr>SCRIPT_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"locate_script"</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mActionScope</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Action<wbr>Target</code></td><td><code class="signature"><a href="ui-inspector-panel-action-target.html">action_target</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Add<wbr>Component<wbr>Filter</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mAddScripts</code></td><td><code class="signature">std::<wbr>shared_<wbr>ptr&lt;<wbr><a href="../../../editor-context.html">script_<wbr>attachment</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mAdvanced</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mApply</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../inspector-panel.html">support::<wbr>tracked_<wbr>command</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Apply<wbr>Editing</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mApplyEntity</code></td><td><code class="signature"><a href="../../../../../engine/core/uuid/uuid.html">core::uuid</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Apply<wbr>Problem</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Apply<wbr>Revision</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mApplyScene</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mChanges</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../inspector-panel.html">copy_<wbr>changes_<wbr>window</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mClipKinds</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../inspector-panel.html">clip_<wbr>kinds</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Component<wbr>Clipboard</code></td><td><code class="signature"><a href="../../../../../engine/core/json/document/json-document.html">core::json::document</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Components<wbr>Drawn</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDrawers</code></td><td><code class="signature"><span class="k">const</span> <a href="../../property-drawer/ui-property-drawer-registry.html">property_<wbr>drawer_<wbr>registry</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Fields<wbr>Marked</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFilterFocus</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFormsWarned</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mListEdit</code></td><td><code class="signature"><a href="../../property-drawer/ui-property-list-edit.html">property_list_edit</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Listener<wbr>Watch</code></td><td><code class="signature">std::<wbr>weak_<wbr>ptr&lt;<wbr><a href="../inspector-panel.html">listener_<wbr>watch</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Locate<wbr>Request</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Marker<wbr>Entity</code></td><td><code class="signature"><a href="../../../../../engine/core/uuid/uuid.html">core::uuid</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMarkerFrame</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMarkerReads</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Marker<wbr>Revision</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMarkers</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="ui-inspector-panel-component-marker.html">component_<wbr>marker</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Marker<wbr>Version</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMenuAnchor</code></td><td><code class="signature"><a href="../../../kit/layout/kit-rect.html">kit::rect</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Menu<wbr>Attachment</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMenuOwner</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mNameEdit</code></td><td><code class="signature"><a href="ui-inspector-panel-action-target.html">action_target</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mObjects</code></td><td><code class="signature"><a href="../../property-drawer/ui-object-source.html">object_source</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Open<wbr>Component<wbr>Groups</code></td><td><code class="signature">std::vector&lt;std::string&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Override<wbr>Counts</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mOverrides</code></td><td><code class="signature">std::optional&lt;<a href="../../../../../engine/core/types.html#symbol-u32">u32</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Overrides<wbr>Asset<wbr>Version</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Overrides<wbr>Entity</code></td><td><code class="signature"><a href="../../../../../engine/core/uuid/uuid.html">core::uuid</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Overrides<wbr>Frame</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Overrides<wbr>Playing</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Overrides<wbr>Revision</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Overrides<wbr>Seen<wbr>Revision</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPartCache</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../inspector-panel.html">asset_<wbr>part_<wbr>cache</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPartSource</code></td><td><code class="signature"><a href="../../property-drawer/ui-asset-part-source.html">asset_part_source</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Priority<wbr>List</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mReveal</code></td><td><code class="signature"><a href="../../../kit/containers/kit-property-reveal.html">kit::property_reveal</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mScaleLock</code></td><td><code class="signature"><a href="../../property-drawer/ui-proportion-lock.html">proportion_lock</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mScaleOwner</code></td><td><code class="signature"><a href="../../../../../engine/ecs/entity/entity.html">ecs::entity</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSceneEdit</code></td><td><code class="signature"><a href="ui-inspector-panel-scene-edit.html">scene_edit</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSelection</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../inspector-panel.html">inspector_<wbr>selection</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Selection<wbr>Changed</code></td><td><code class="signature"><a href="../../../../../engine/core/event/event-subscription.html">core::event_subscription</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Selection<wbr>Scope</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Sky<wbr>Time<wbr>Refused</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Sprite<wbr>Needs<wbr>Choice</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">NAME_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"name"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">OPEN_<wbr>SCRIPT_<wbr>ITEM</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"Open script"</span></code></td><td>The items of a section&#x27;s context menu, of the entity pin&#x27;s and of the settings menu, keyed by their labels.</td></tr>
<tr><td>public</td><td><code class="signature">OVERRIDE_<wbr>RECOUNT_<wbr>FRAMES</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">15</span></code></td><td>While playing, the prefab banner counts its instance&#x27;s overrides at most once per this many simulated frames (about a quarter of a second at 60 fixed updates a second): the game moves values without a command, and the count&#x27;s diff reads every entity of the instance and its asset.</td></tr>
<tr><td>public</td><td><code class="signature">PIN_<wbr>WITH_<wbr>CHILDREN_<wbr>ITEM</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"Pin with children"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">REMOVE_ITEM</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"Remove"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">REMOVE_<wbr>SCRIPT_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"remove_script"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">REVERT_<wbr>PREFAB_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"prefab_revert"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">SETTINGS_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"settings"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">SETTINGS_<wbr>MENU_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"settings_menu"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">SHOW_<wbr>IN_<wbr>FOLDER_<wbr>ITEM</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"Show in folder"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">UNPIN_<wbr>ALL_<wbr>ITEM</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"Unpin everything on it"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">UNPIN_<wbr>ENTITY_<wbr>ITEM</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"Unpin entity"</span></code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `advanced` {#function-advanced}

<div class="function-declaration" id="function-advanced-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> advanced() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Whether the settings menu&#x27;s Advanced is on: the Entity section then shows the guid and the entity&#x27;s own components, and asset references their guids. Off at every launch; never saved or on the protocol.</p>

#### `changed_in_play` {#function-changed-in-play}

<div class="function-declaration" id="function-changed-in-play-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> changed_in_play(
    std::string_view component) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when the last draw marked the component (registered name) of the selected entity as changed in play. False while editing and for a component the last draw did not show.</p>

#### `components_drawn` {#function-components-drawn}

<div class="function-declaration" id="function-components-drawn-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/types.html#symbol-u32">u32</a> components_drawn() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The user components the last draw showed as sections (a script component once, whatever its entries; the entity&#x27;s own components, which the entity block and the Entity section show, are not counted).</p>

#### `decorate` {#function-decorate}

<div class="function-declaration" id="function-decorate-1"><pre><code><span class="k">void</span> decorate(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-panel-shell.html">kit::panel_shell</a> &amp;shell) <span class="k">override</span>;</code></pre></div>

<p>The body begins at the window&#x27;s edges (<code>kit::panel_shell::set_flush</code>): the sections fill across the panel.</p>

#### `draw_contents` {#function-draw-contents}

<div class="function-declaration" id="function-draw-contents-1"><pre><code><span class="k">void</span> draw_contents(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-panel-shell.html">kit::panel_shell</a> &amp;shell) <span class="k">override</span>;</code></pre></div>

<p>The body for the primary selection, in the shell&#x27;s content (an empty state without a scene or a live selected entity). Nothing without a current kit context.</p>

#### `fields_marked` {#function-fields-marked}

<div class="function-declaration" id="function-fields-marked-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/types.html#symbol-u32">u32</a> fields_marked() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The fields the last draw asked marks for (0 while editing, when rows carry none): what open sections show.</p>

#### `layer_name` {#function-layer-name}

<div class="function-declaration" id="function-layer-name-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> std::string layer_name(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../../../engine/core/types.html#symbol-u8">u8</a> layer);</code></pre></div>

<p>The name the Layer row shows for a layer index: the layer&#x27;s name in the project&#x27;s layer table, or &quot;Layer &quot; and its index where the table names none (&quot;Layer 3&quot;).</p>

#### `marker_reads` {#function-marker-reads}

<div class="function-declaration" id="function-marker-reads-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/types.html#symbol-u32">u32</a> marker_reads() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Components read only for their change marker since the panel was made (collapsed ones, once per cache key): a test of the cache.</p>

#### `override_counts` {#function-override-counts}

<div class="function-declaration" id="function-override-counts-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/types.html#symbol-u32">u32</a> override_counts() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>How many times the prefab banner counted its instance&#x27;s overrides since the panel was made: a test of the cache, which counts again for another instance or asset version, for a scene revision once it held for a frame, and while playing at most every <code>OVERRIDE_RECOUNT_FRAMES</code> simulated frames.</p>

#### `reveal` {#function-reveal}

<div class="function-declaration" id="function-reveal-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../../../kit/containers/kit-property-reveal.html">kit::property_reveal</a> &amp;reveal() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The reveal request <code>reveal_pin</code> made and the highlight it shows.</p>

#### `reveal_pin` {#function-reveal-pin}

<div class="function-declaration" id="function-reveal-pin-1"><pre><code><span class="k">void</span> reveal_pin(
    <span class="k">const</span> <a href="../../../persist-list/persist-entry.html">persist_entry</a> &amp;entry);</code></pre></div>

<p>Sends the inspector to what a pin keeps (the Persist panel&#x27;s rows): an entity pin to the entity block, a component pin to its section&#x27;s header, a field pin to its field&#x27;s row (a script&#x27;s fields pin to its section&#x27;s header), opening the section and the groups on the way, scrolling it into view and lighting it in the persist tone (<code><a href="../../../kit/containers/kit-property-reveal.html">kit::property_reveal</a></code>). A pin on one of the entity&#x27;s own components goes where the panel shows it: its name (or disabled tag) to the entity block, its layer to the Entity section&#x27;s Layer row, its parent link or prefab markers to their group in Advanced, else to the Entity section&#x27;s header. The pin&#x27;s entity must be the one selected by the next draw; a target that draw does not meet within <code>kit::REVEAL_PATIENCE</code> frames of the grid is dropped.</p>

#### `section_key` {#function-section-key}

<div class="function-declaration" id="function-section-key-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> std::string section_key(
    std::string_view component,
    std::string_view pointer);</code></pre></div>

<p>The key of the section that shows a component&#x27;s value at <code>pointer</code>: the registered name, or for a script component the entry the pointer is in (&quot;<code>conjure.scripting.<a href="../../../../../engine/scripting/script-component/script-component.html">script_component</a></code>[1]&quot; for &quot;/scripts/1/fields/speed&quot;; the first entry for a pointer outside every entry).</p>

#### `set_advanced` {#function-set-advanced}

<div class="function-declaration" id="function-set-advanced-1"><pre><code><span class="k">void</span> set_advanced(
    <span class="k">bool</span> advanced) <span class="k">noexcept</span>;</code></pre></div>

<p>Turns Advanced on or off, as the settings menu&#x27;s item does (from the next draw).</p>

#### `take_locate_request` {#function-take-locate-request}

<div class="function-declaration" id="function-take-locate-request-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/types.html#symbol-u64">u64</a> take_locate_request() <span class="k">noexcept</span>;</code></pre></div>

<p>The class hash of the missing script to locate in the open scene, once after a press, or zero. The workspace takes it after drawing the panels and opens the file picker.</p>

### Private

#### `apply_prefab` {#function-apply-prefab}

<div class="function-declaration" id="function-apply-prefab-1"><pre><code><span class="k">void</span> apply_prefab(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../../../engine/core/uuid/uuid.html">core::uuid</a> &amp;guid);</code></pre></div>

#### `asset_labels` {#function-asset-labels}

<div class="function-declaration" id="function-asset-labels-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="../../property-drawer.html#symbol-ui-asset-name-fn">asset_name_fn</a> asset_labels(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `choose_value_form` {#function-choose-value-form}

<div class="function-declaration" id="function-choose-value-form-1"><pre><code><span class="k">void</span> choose_value_form(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    std::string_view key,
    std::string_view form);</code></pre></div>

<p>Keeps the form a value is shown in: for this editor, and in the user&#x27;s settings where it keeps the widths a person drags.</p>

#### `draw_add_button` {#function-draw-add-button}

<div class="function-declaration" id="function-draw-add-button-1"><pre><code><span class="k">static</span> <span class="k">bool</span> draw_add_button(
    <span class="k">const</span> <a href="../../../kit/containers/kit-property-grid.html">kit::property_grid</a> &amp;grid,
    <a href="../../../kit/layout/kit-rect.html">kit::rect</a> &amp;button,
    std::string_view reason);</code></pre></div>

#### `draw_add_component` {#function-draw-add-component}

<div class="function-declaration" id="function-draw-add-component-1"><pre><code><span class="k">void</span> draw_add_component(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../kit/containers/kit-property-grid.html">kit::property_grid</a> &amp;grid,
    <span class="k">const</span> <a href="../../../../../engine/core/uuid/uuid.html">core::uuid</a> &amp;guid);</code></pre></div>

#### `draw_component` {#function-draw-component}

<div class="function-declaration" id="function-draw-component-1"><pre><code><span class="k">void</span> draw_component(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-property-grid.html">kit::property_grid</a> &amp;grid,
    <span class="k">const</span> <a href="../../../../../engine/core/uuid/uuid.html">core::uuid</a> &amp;guid,
    std::string_view typeName);</code></pre></div>

#### `draw_component_menu` {#function-draw-component-menu}

<div class="function-declaration" id="function-draw-component-menu-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> draw_component_menu(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../kit/containers/kit-property-section.html">kit::property_section</a> &amp;section,
    <span class="k">const</span> <a href="../../../../../engine/core/uuid/uuid.html">core::uuid</a> &amp;guid,
    std::string_view typeName,
    <span class="k">const</span> <a href="../../../../../engine/core/json/document/json-document.html">core::json::document</a> *value,
    std::optional&lt;<a href="../../../../../engine/core/types.html#symbol-usize">usize</a>&gt; scriptEntry,
    <span class="k">bool</span> missingScript = false,
    <span class="k">const</span> <a href="../inspector-panel.html">script_key</a> *sharedScript = nullptr,
    <a href="../../../../../engine/core/types.html#symbol-u64">u64</a> attachment = <span class="mi">0</span>);</code></pre></div>

#### `draw_entity_block` {#function-draw-entity-block}

<div class="function-declaration" id="function-draw-entity-block-1"><pre><code><span class="k">void</span> draw_entity_block(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-property-grid.html">kit::property_grid</a> &amp;grid,
    <span class="k">const</span> <a href="../../../../../engine/core/uuid/uuid.html">core::uuid</a> &amp;guid);</code></pre></div>

#### `draw_entity_pin` {#function-draw-entity-pin}

<div class="function-declaration" id="function-draw-entity-pin-1"><pre><code><span class="k">void</span> draw_entity_pin(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../../../engine/core/uuid/uuid.html">core::uuid</a> &amp;guid,
    <span class="k">const</span> <a href="../../../kit/layout/kit-rect.html">kit::rect</a> &amp;bounds);</code></pre></div>

#### `draw_entity_section` {#function-draw-entity-section}

<div class="function-declaration" id="function-draw-entity-section-1"><pre><code><span class="k">void</span> draw_entity_section(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-property-grid.html">kit::property_grid</a> &amp;grid,
    <span class="k">const</span> <a href="../../../../../engine/core/uuid/uuid.html">core::uuid</a> &amp;guid);</code></pre></div>

#### `draw_layer` {#function-draw-layer}

<div class="function-declaration" id="function-draw-layer-1"><pre><code><span class="k">void</span> draw_layer(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-property-section.html">kit::property_section</a> &amp;section,
    <span class="k">const</span> <a href="../../../../../engine/core/uuid/uuid.html">core::uuid</a> &amp;guid,
    <span class="k">const</span> <a href="../../../../../engine/core/json/document/json-document.html">core::json::document</a> *live);</code></pre></div>

#### `draw_locked_header` {#function-draw-locked-header}

<div class="function-declaration" id="function-draw-locked-header-1"><pre><code><span class="k">static</span> <span class="k">void</span> draw_locked_header(
    <a href="../../../kit/containers/kit-property-grid.html">kit::property_grid</a> &amp;grid,
    <span class="k">bool</span> enabled,
    std::string name,
    std::string_view hint);</code></pre></div>

#### `draw_own_component` {#function-draw-own-component}

<div class="function-declaration" id="function-draw-own-component-1"><pre><code><span class="k">void</span> draw_own_component(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-property-section.html">kit::property_section</a> &amp;section,
    <span class="k">const</span> <a href="../../../../../engine/core/uuid/uuid.html">core::uuid</a> &amp;guid,
    std::string_view typeName);</code></pre></div>

#### `draw_scene` {#function-draw-scene}

<div class="function-declaration" id="function-draw-scene-1"><pre><code><span class="k">void</span> draw_scene(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `draw_scripts` {#function-draw-scripts}

<div class="function-declaration" id="function-draw-scripts-1"><pre><code><span class="k">void</span> draw_scripts(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-property-grid.html">kit::property_grid</a> &amp;grid,
    <span class="k">const</span> <a href="../../../../../engine/core/uuid/uuid.html">core::uuid</a> &amp;guid,
    std::string_view typeName,
    <a href="../../../../../engine/core/json/document/json-document.html">core::json::document</a> &amp;value);</code></pre></div>

#### `draw_settings` {#function-draw-settings}

<div class="function-declaration" id="function-draw-settings-1"><pre><code><span class="k">void</span> draw_settings(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../kit/layout/kit-rect.html">kit::rect</a> &amp;bounds);</code></pre></div>

#### `forget_apply` {#function-forget-apply}

<div class="function-declaration" id="function-forget-apply-1"><pre><code><span class="k">void</span> forget_apply();</code></pre></div>

#### `icon_of` {#function-icon-of}

<div class="function-declaration" id="function-icon-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> std::string_view icon_of(
    std::string_view registered) <span class="k">noexcept</span>;</code></pre></div>

#### `marker_of` {#function-marker-of}

<div class="function-declaration" id="function-marker-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="ui-inspector-panel-component-marker.html">component_marker</a> &amp;marker_of(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../../../engine/core/uuid/uuid.html">core::uuid</a> &amp;guid,
    std::string_view typeName,
    <span class="k">const</span> <a href="../../../../../engine/core/json/document/json-document.html">core::json::document</a> *value);</code></pre></div>

#### `override_count` {#function-override-count}

<div class="function-declaration" id="function-override-count-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="../../../../../engine/core/types.html#symbol-u32">u32</a>&gt; override_count(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../../../engine/core/uuid/uuid.html">core::uuid</a> &amp;guid);</code></pre></div>

#### `refresh_marker_key` {#function-refresh-marker-key}

<div class="function-declaration" id="function-refresh-marker-key-1"><pre><code><span class="k">void</span> refresh_marker_key(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../../../engine/core/uuid/uuid.html">core::uuid</a> &amp;guid);</code></pre></div>

#### `take_apply_answer` {#function-take-apply-answer}

<div class="function-declaration" id="function-take-apply-answer-1"><pre><code><span class="k">void</span> take_apply_answer(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../../../engine/core/uuid/uuid.html">core::uuid</a> &amp;shown);</code></pre></div>

## Implementation Notes

<!-- doc-content:notes:start -->
A script's section asks `script_build::section` for its state and draws the note or, for a missing class, the buttons
**Locate** and **Remove** above the disabled values. A missing section folds under a key of its own, so the buttons show
even when the script's section was folded.

Remove is handled here and takes the selected entry alone. For Locate the panel only keeps the class hash, and
`editor_workspace` takes it with `take_locate_request` after the panels are drawn. See [Script
sections](../../../guides/workspace-ui.md#script-sections).
<!-- doc-content:notes:end -->

<!-- doc-legacy-anchors:start -->
<a id="function-draw-entity-header"></a>
<a id="function-draw-entity-header-1"></a>
<a id="function-layer-text"></a>
<a id="function-layer-text-1"></a>
<!-- doc-legacy-anchors:end -->
