---
kind: header
---

[Editor](../../../../editor.md) → [User Interface](../../../user-interface.md)

# persist_panel.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/ui/panels/persist_panel.h` |
| API ↗ | [The editor](../../../../../api/editor/index.md), [The workspace UI](../../../../../api/editor/workspace-ui.md) |

<p>Declarations for <code><a href="persist-panel/ui-persist-panel.html">persist_panel</a>.h</code>.</p>



## Classes

| File | Description |
|---|---|
| [`ui::persist_panel`](persist-panel/ui-persist-panel.md) |  |

## Enumerations

### `ui::persist_panel::pin_action` {#symbol-ui-persist-panel-pin-action}

```cpp
enum class pin_action : u8 {
    NONE = 0,
    GO_TO,          // the row was pressed or activated
    UNPIN           // its unpin was pressed
};
```

What a pin&#x27;s row asked for in the frame it was drawn.

## Forward Declarations

### `scene` {#symbol-scene}

```cpp
class scene;
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
