---
kind: header
---

[Editor](../../../../editor.md) → [User Interface](../../../user-interface.md)

# toolbar_panel.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/ui/panels/toolbar_panel.h` |
| API ↗ | [The editor](../../../../../api/editor/index.md), [The toolbar and the status bar](../../../../../api/editor/toolbar-and-status-bar.md), [The workspace UI](../../../../../api/editor/workspace-ui.md) |

<p>The toolbar (drawn with the widget kit): a fixed bar under the main menu bar, not a dock node and not a panel, so it cannot be closed, undocked or lost. It is the mockup&#x27;s toolbar strip (40 px, the theme&#x27;s toolbar fill, a line2 edge below), left to right:</p>

## Structs

| File | Description |
|---|---|
| [`ui::toolbar_panel::pinned_pin`](toolbar-panel/ui-toolbar-panel-pinned-pin.md) | One pin as its row shows it, kept between frames so the row&#x27;s views stay valid. |

## Classes

| File | Description |
|---|---|
| [`ui::toolbar_panel`](toolbar-panel/ui-toolbar-panel.md) |  |

## Forward Declarations

### `kit::toolbar_strip` {#symbol-kit-toolbar-strip}

```cpp
class toolbar_strip;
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
<a id="internals-and-algorithms"></a>
<a id="structs-and-types"></a>
<a id="tests"></a>
<a id="threading-model"></a>
<a id="toolbar_panel"></a>
<a id="toolbar_paneldraw_contents"></a>
<a id="toolbar_panelmstepcount"></a>
<a id="toolbar_paneltoolbar_panel"></a>
<a id="toolbar_paneltoolbar_panel_1"></a>
<a id="uitoolbar_panel"></a>
<a id="uitoolbar_paneldraw_contents"></a>
<a id="uitoolbar_panelmstepcount"></a>
<a id="uitoolbar_paneltoolbar_panel"></a>
<a id="uitoolbar_paneltoolbar_panel_1"></a>
<a id="variables-and-properties"></a>
<!-- doc-legacy-anchors:end -->
