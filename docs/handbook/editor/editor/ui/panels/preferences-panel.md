---
kind: header
---

[Editor](../../../../editor.md) → [User Interface](../../../user-interface.md)

# preferences_panel.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/ui/panels/preferences_panel.h` |
| C++ guides | [The workspace UI](../../guides/workspace-ui.md) |

<p>The Preferences window (registry name &quot;preferences&quot;), opened with Edit &gt; Preferences..., on the start screen too: what one person chose for the editor, whatever project is open. A window of its own (<code>kit::panel_shell::set_window</code>) with a search and a list of pages at its left: Graphics, Scene View, Inspector, Undo History, Themes, and Code Font. The styles of box selection are cards that show what each selects, and that stand still where the system asks for less motion. Drawn with the widget kit alone.</p>



## Classes

| File | Description |
|---|---|
| [`ui::preferences_panel`](preferences-panel/ui-preferences-panel.md) |  |

## Forward Declarations

### `ui::settings_window` {#symbol-ui-settings-window}

```cpp
class settings_window;
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
