---
kind: header
---

[Editor](../../../../editor.md) → [User Interface](../../../user-interface.md)

# asset_properties_panel.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/ui/panels/asset_properties_panel.h` |
| C++ guides | [The editor](../../guides/index.md), [The workspace UI](../../guides/workspace-ui.md) |

<p>Declarations for <code><a href="asset-properties-panel/ui-asset-properties-panel.html">asset_properties_panel</a>.h</code>.</p>



## Classes

| File | Description |
|---|---|
| [`ui::asset_properties_panel`](asset-properties-panel/ui-asset-properties-panel.md) | The project&#x27;s Properties panel and each open file&#x27;s sidebar. An explicit open overrides the panel&#x27;s lock for this session. Settings and cooked facts come from the source&#x27;s importer. |

## Enumerations

### `ui::asset_properties_panel::preview_kind` {#symbol-ui-asset-properties-panel-preview-kind}

```cpp
enum class preview_kind : u8 {
    PICTURE,
    SOUND,
    MODEL
};
```

The view beside a file&#x27;s shared Properties settings.

## Forward Declarations

### `ui::asset_properties_panel::state` {#symbol-ui-asset-properties-panel-state}

```cpp
struct state;
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
