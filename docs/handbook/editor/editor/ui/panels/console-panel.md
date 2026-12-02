---
kind: header
---

[Editor](../../../../editor.md) → [User Interface](../../../user-interface.md)

# console_panel.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/ui/panels/console_panel.h` |
| API ↗ | [The editor](../../../../../api/editor/index.md), [The workspace UI](../../../../../api/editor/workspace-ui.md) |

<p>The console, drawn with the widget kit alone: a tool strip (the least level shown, a category filter, Auto-scroll, Clear and the ring&#x27;s entry count) over a <code><a href="../../kit/views/kit-list-view.html">kit::list_view</a></code> of the <code><a href="../../console-buffer/console-buffer.html">console_buffer</a></code>&#x27;s lines in the <code>LOG</code> look (the local time each was logged at, &quot;12:02:41.118&quot;, its level, category and message). The panel keeps the sequence numbers of the lines its filter matches, adds those of the lines pushed since the last frame and drops those the ring let go, and reads only the lines it shows, by number, into one reused record: a frame&#x27;s work follows the new lines and the visible ones, never the ring, and steady frames allocate nothing. Every matching line the ring holds is listed. Its tab&#x27;s badge counts the warnings and errors since the last clear, in the play tone.</p>



## Classes

| File | Description |
|---|---|
| [`ui::console_panel`](console-panel/ui-console-panel.md) |  |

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
