---
kind: header
---

[Editor](../../../../editor.md) → [User Interface](../../../user-interface.md)

# inspector_panel.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/ui/panels/inspector_panel.h` |
| C++ guides | [The editor](../../guides/index.md), [The workspace UI](../../guides/workspace-ui.md) |

<p>The inspector, drawn with the widget kit alone. A single object uses <code>component.set</code> with a coalesce key per drag. A selection shares the fields of the components and the scripts on every object. Its property drawers commit one <code>component.set_many</code> per gesture.</p>

## Structs

| File | Description |
|---|---|
| [`ui::inspector_panel::action_target`](inspector-panel/ui-inspector-panel-action-target.md) |  |
| [`ui::inspector_panel::component_marker`](inspector-panel/ui-inspector-panel-component-marker.md) | Whether one component of the selected entity differs from the snapshot of <code>play.start</code>, and that snapshot (its rows compare their values with it). |
| [`ui::inspector_panel::scene_edit`](inspector-panel/ui-inspector-panel-scene-edit.md) |  |

## Classes

| File | Description |
|---|---|
| [`ui::inspector_panel`](inspector-panel/ui-inspector-panel.md) |  |

## Forward Declarations

### `ui::asset_part_cache` {#symbol-ui-asset-part-cache}

```cpp
class asset_part_cache;
```

### `ui::clip_kinds` {#symbol-ui-clip-kinds}

```cpp
class clip_kinds;
```

### `ui::copy_changes_window` {#symbol-ui-copy-changes-window}

```cpp
class copy_changes_window;
```

### `ui::inspector_selection` {#symbol-ui-inspector-selection}

```cpp
class inspector_selection;
```

### `ui::listener_watch` {#symbol-ui-listener-watch}

```cpp
struct listener_watch;
```

### `ui::script_key` {#symbol-ui-script-key}

```cpp
struct script_key;
```

### `ui::support::tracked_command` {#symbol-ui-support-tracked-command}

```cpp
class tracked_command;
```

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
<a id="dependencies"></a>
<a id="direct-header-dependencies"></a>
<a id="extension-points"></a>
<a id="functions"></a>
<a id="inspector_panel"></a>
<a id="inspector_panelcomponents_drawn"></a>
<a id="inspector_paneldraw_add_component"></a>
<a id="inspector_paneldraw_component"></a>
<a id="inspector_paneldraw_contents"></a>
<a id="inspector_paneldraw_entity_header"></a>
<a id="inspector_panelinspector_panel"></a>
<a id="inspector_panelinspector_panel_1"></a>
<a id="inspector_panelmaddcomponentfilter"></a>
<a id="inspector_panelmcomponentsdrawn"></a>
<a id="inspector_panelmdrawers"></a>
<a id="inspector_panelmnamebuffer"></a>
<a id="internals-and-algorithms"></a>
<a id="structs-and-types"></a>
<a id="tests"></a>
<a id="threading-model"></a>
<a id="uiinspector_panel"></a>
<a id="uiinspector_panelcomponents_drawn"></a>
<a id="uiinspector_paneldraw_add_component"></a>
<a id="uiinspector_paneldraw_component"></a>
<a id="uiinspector_paneldraw_contents"></a>
<a id="uiinspector_paneldraw_entity_header"></a>
<a id="uiinspector_panelinspector_panel"></a>
<a id="uiinspector_panelinspector_panel_1"></a>
<a id="uiinspector_panelmaddcomponentfilter"></a>
<a id="uiinspector_panelmcomponentsdrawn"></a>
<a id="uiinspector_panelmdrawers"></a>
<a id="uiinspector_panelmnamebuffer"></a>
<a id="variables-and-properties"></a>
<!-- doc-legacy-anchors:end -->
