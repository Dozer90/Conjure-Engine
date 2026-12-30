---
kind: header
---

[Editor](../../../../editor.md) → [User Interface](../../../user-interface.md)

# console_panel.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/ui/panels/console_panel.h` |
| C++ guides | [The editor](../../guides/index.md), [The workspace UI](../../guides/workspace-ui.md) |

<p>The Console: per-user Levels and Group duplicates, a search, Auto-scroll and Clear. Keep matching sequence numbers in arrival order. A repeat moves its group to the latest occurrence. Only arrivals, evictions and filter or grouping changes update the row index. Steady frames read the visible rows by number and allocate nothing. The tab&#x27;s badge still counts the warnings and errors since the last clear.</p>



## Classes

| File | Description |
|---|---|
| [`ui::console_panel`](console-panel/ui-console-panel.md) |  |

## Forward Declarations

### `ui::console_panel::groups` {#symbol-ui-console-panel-groups}

```cpp
struct groups;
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
<a id="console_panel"></a>
<a id="console_panelconsole_panel"></a>
<a id="console_panelconsole_panel_1"></a>
<a id="console_paneldraw_contents"></a>
<a id="console_panellines_drawn"></a>
<a id="console_panelmautoscroll"></a>
<a id="console_panelmcategoryfilter"></a>
<a id="console_panelmin_level"></a>
<a id="console_panelmlinesdrawn"></a>
<a id="console_panelmminlevel"></a>
<a id="console_panelmnewestseqshown"></a>
<a id="console_panelnewest_seq_shown"></a>
<a id="console_panelset_min_level"></a>
<a id="constructors"></a>
<a id="constructors-and-destructors"></a>
<a id="declaration-summaries"></a>
<a id="dependencies"></a>
<a id="direct-header-dependencies"></a>
<a id="extension-points"></a>
<a id="functions"></a>
<a id="internals-and-algorithms"></a>
<a id="structs"></a>
<a id="structs-and-types"></a>
<a id="tests"></a>
<a id="threading-model"></a>
<a id="uiconsole_panel"></a>
<a id="uiconsole_panelconsole_panel"></a>
<a id="uiconsole_panelconsole_panel_1"></a>
<a id="uiconsole_paneldraw_contents"></a>
<a id="uiconsole_panellines_drawn"></a>
<a id="uiconsole_panelmautoscroll"></a>
<a id="uiconsole_panelmcategoryfilter"></a>
<a id="uiconsole_panelmin_level"></a>
<a id="uiconsole_panelmlinesdrawn"></a>
<a id="uiconsole_panelmminlevel"></a>
<a id="uiconsole_panelmnewestseqshown"></a>
<a id="uiconsole_panelnewest_seq_shown"></a>
<a id="uiconsole_panelset_min_level"></a>
<a id="variables-and-properties"></a>
<!-- doc-legacy-anchors:end -->
