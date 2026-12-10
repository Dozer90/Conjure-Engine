---
kind: header
---

[Editor](../../../../editor.md) → [User Interface](../../../user-interface.md)

# persist_panel.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/ui/panels/persist_panel.h` |
| API ↗ | [The editor](../../../../../api/editor/index.md), [The workspace UI](../../../../../api/editor/workspace-ui.md) |

<p>The Persist panel (registry name &quot;persist&quot;, open by default, docked beside Assets), drawn with the widget kit alone. While playing or paused a tool row says what Stop does with the pins and offers Unpin all, and a <code><a href="../../kit/views/kit-table-view.html">kit::table_view</a></code> lists every pin of the play session in pin order (the mockup&#x27;s columns 150 170 1fr 150 26): the entity by its name (its guid shortened where it has none or is gone), what the pin keeps in the inspector&#x27;s names (<code>target_text</code>: &quot;Transform &gt; Position&quot;, &quot;Sprite&quot;, &quot;Whole entity&quot;), the edit (a value&#x27;s short form when play started, <code>before_summary</code>, an arrow, and as it is now, <code>value_summary</code>: the value Stop keeps, read when play stops) with what Stop does otherwise than apply it (destroyed in play: skipped; created in play or a component added in play: kept whole), who changed it last in play (<code>changed_by_text</code> of <code>play_controller::changed_by</code>: the Inspector, a gizmo drag, the editor, an AI client or the game), and a persist-toned unpin on each row. While editing it says how pins are made and shows what the last stop did with them (applied, and a table of the skipped pins with the reason) until the next <code>play.start</code>.</p>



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
