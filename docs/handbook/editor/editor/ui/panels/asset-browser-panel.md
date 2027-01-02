---
kind: header
---

[Editor](../../../../editor.md) → [User Interface](../../../user-interface.md)

# asset_browser_panel.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/ui/panels/asset_browser_panel.h` |
| C++ guides | [The editor](../../guides/index.md), [The workspace UI](../../guides/workspace-ui.md) |

<p>The asset browser, drawn with the widget kit: a tree of the project&#x27;s folders (<code><a href="../../kit/views/kit-tree-view.html">kit::tree_view</a></code>) beside what the open one holds, its folders first, then its primary assets, as a list (<code><a href="../../kit/views/kit-table-view.html">kit::table_view</a></code>: Name in the code font, Type, Status; Type and Status resizable by the grips before them (their leading edges; Name takes what they leave), a double click on one giving it its width back) or as tiles (<code><a href="../../kit/views/kit-grid-view.html">kit::grid_view</a></code>), a divider between the two that drags (<code><a href="../../kit/views/kit-split-view.html">kit::split_view</a></code>), under a tool strip with the filter, List and Tiles, the file to import and Import; all through asset.*, <code>prefab.instantiate</code> and <code>script.open</code>, with scenes opened through the workspace (<code>scene.open</code> behind its unsaved-changes question).</p>

## Structs

| File | Description |
|---|---|
| [`ui::asset_browser_panel::asset_row`](asset-browser-panel/ui-asset-browser-panel-asset-row.md) | One row of the table: a primary asset of the database, or a folder in the open one. |
| [`ui::asset_browser_panel::folder_row`](asset-browser-panel/ui-asset-browser-panel-folder-row.md) | One folder of the tree. |
| [`ui::asset_browser_panel::listed_asset`](asset-browser-panel/ui-asset-browser-panel-listed-asset.md) | An asset the panel may list: its path below assets://, its record&#x27;s index, and whether its file is gone. |
| [`ui::asset_browser_panel::worded_title`](asset-browser-panel/ui-asset-browser-panel-worded-title.md) | A type&#x27;s registered name or a status&#x27;s name and its title as the Type or Status column shows it (<code>display::asset_type_title</code>, <code>display::asset_status_title</code>). |
| [`ui::properties_request`](asset-browser-panel/ui-properties-request.md) | A file selection for Properties or a file tab. An explicit Properties action overrides its lock. |

## Classes

| File | Description |
|---|---|
| [`ui::asset_browser_panel`](asset-browser-panel/ui-asset-browser-panel.md) |  |

## Enumerations

### `ui::clip_kind_shown` {#symbol-ui-clip-kind-shown}

```cpp
enum class clip_kind_shown : u8;
```

## Forward Declarations

### `ui::asset_browser_panel::folder_delete` {#symbol-ui-asset-browser-panel-folder-delete}

```cpp
struct folder_delete;
```

### `ui::asset_browser_panel::missing_delete` {#symbol-ui-asset-browser-panel-missing-delete}

```cpp
struct missing_delete;
```

A missing source with surviving users waiting for a replacement or an explicit clear.

### `ui::asset_browser_panel::move_state` {#symbol-ui-asset-browser-panel-move-state}

```cpp
struct move_state;
```

### `ui::asset_folder_list` {#symbol-ui-asset-folder-list}

```cpp
class asset_folder_list;
```

### `ui::asset_pictures` {#symbol-ui-asset-pictures}

```cpp
class asset_pictures;
```

### `ui::clip_kinds` {#symbol-ui-clip-kinds}

```cpp
class clip_kinds;
```

### `ui::drop_plan` {#symbol-ui-drop-plan}

```cpp
struct drop_plan;
```

### `ui::drop_progress` {#symbol-ui-drop-progress}

```cpp
struct drop_progress;
```

### `ui::prompt` {#symbol-ui-prompt}

```cpp
class prompt;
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
<a id="asset_browser_panel"></a>
<a id="asset_browser_panelasset_browser_panel"></a>
<a id="asset_browser_panelasset_browser_panel_1"></a>
<a id="asset_browser_panelcancel_pending_delete"></a>
<a id="asset_browser_panelconfirm_pending_delete"></a>
<a id="asset_browser_paneldraw_contents"></a>
<a id="asset_browser_paneldraw_delete_confirmation"></a>
<a id="asset_browser_paneldraw_table"></a>
<a id="asset_browser_panelhas_pending_delete"></a>
<a id="asset_browser_panelmconfirmopenrequested"></a>
<a id="asset_browser_panelmfilter"></a>
<a id="asset_browser_panelmimportpath"></a>
<a id="asset_browser_panelmpendingdeletepath"></a>
<a id="asset_browser_panelmpendingdeleteuuid"></a>
<a id="asset_browser_panelmrowsdrawn"></a>
<a id="asset_browser_panelmselectedpath"></a>
<a id="asset_browser_panelpending_delete_path"></a>
<a id="asset_browser_panelrequest_delete"></a>
<a id="asset_browser_panelrows_drawn"></a>
<a id="asset_browser_panelselected_path"></a>
<a id="constructors"></a>
<a id="constructors-and-destructors"></a>
<a id="declaration-summaries"></a>
<a id="dependencies"></a>
<a id="direct-header-dependencies"></a>
<a id="extension-points"></a>
<a id="functions"></a>
<a id="internals-and-algorithms"></a>
<a id="structs-and-types"></a>
<a id="tests"></a>
<a id="threading-model"></a>
<a id="uiasset_browser_panel"></a>
<a id="uiasset_browser_panelasset_browser_panel"></a>
<a id="uiasset_browser_panelasset_browser_panel_1"></a>
<a id="uiasset_browser_panelcancel_pending_delete"></a>
<a id="uiasset_browser_panelconfirm_pending_delete"></a>
<a id="uiasset_browser_paneldraw_contents"></a>
<a id="uiasset_browser_paneldraw_delete_confirmation"></a>
<a id="uiasset_browser_paneldraw_table"></a>
<a id="uiasset_browser_panelhas_pending_delete"></a>
<a id="uiasset_browser_panelmconfirmopenrequested"></a>
<a id="uiasset_browser_panelmfilter"></a>
<a id="uiasset_browser_panelmimportpath"></a>
<a id="uiasset_browser_panelmpendingdeletepath"></a>
<a id="uiasset_browser_panelmpendingdeleteuuid"></a>
<a id="uiasset_browser_panelmrowsdrawn"></a>
<a id="uiasset_browser_panelmselectedpath"></a>
<a id="uiasset_browser_panelpending_delete_path"></a>
<a id="uiasset_browser_panelrequest_delete"></a>
<a id="uiasset_browser_panelrows_drawn"></a>
<a id="uiasset_browser_panelselected_path"></a>
<a id="variables-and-properties"></a>
<!-- doc-legacy-anchors:end -->
