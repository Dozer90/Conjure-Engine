---
kind: header
---

[Editor](../../../../editor.md) → [User Interface](../../../user-interface.md)

# profiler_panel.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/ui/panels/profiler_panel.h` |
| API ↗ | [The editor](../../../../../api/editor/index.md), [The workspace UI](../../../../../api/editor/workspace-ui.md) |

<p>The profiler, drawn with the widget kit alone: a tool row with Pause, then a property grid of the engine&#x27;s <code><a href="../../../../engine/engine/frame-stats/frame-stats.html">frame_stats</a></code>: the Frame section&#x27;s plot of the frame times (the kit&#x27;s sparkline, 80 px across) over the latest frame&#x27;s time, the average over the last 60 frames, its fixed steps, jobs and whether it dropped fixed time; the Phases section&#x27;s time of each system phase, the submit and the pacer&#x27;s sleep in the latest frame; the World section&#x27;s entities and the frame memory&#x27;s high water; and, only in an editor with a script runtime (not --no-scripting, not a build without scripting), the Scripts section&#x27;s managed figures of the latest frame: the bytes the main thread allocated on the managed heap, the heap&#x27;s size and the collections (all 0 while no script host is ready). Pause holds the plot on the frames it showed (the numbers stay live).</p>



## Classes

| File | Description |
|---|---|
| [`ui::profiler_panel`](profiler-panel/ui-profiler-panel.md) |  |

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
<a id="profiler_panel"></a>
<a id="profiler_paneldraw_contents"></a>
<a id="profiler_panelmhistory"></a>
<a id="profiler_panelmpaused"></a>
<a id="profiler_panelmsamplesplotted"></a>
<a id="profiler_panelprofiler_panel"></a>
<a id="profiler_panelprofiler_panel_1"></a>
<a id="profiler_panelsamples_plotted"></a>
<a id="structs"></a>
<a id="structs-and-types"></a>
<a id="tests"></a>
<a id="threading-model"></a>
<a id="uiprofiler_panel"></a>
<a id="uiprofiler_paneldraw_contents"></a>
<a id="uiprofiler_panelmhistory"></a>
<a id="uiprofiler_panelmpaused"></a>
<a id="uiprofiler_panelmsamplesplotted"></a>
<a id="uiprofiler_panelprofiler_panel"></a>
<a id="uiprofiler_panelprofiler_panel_1"></a>
<a id="uiprofiler_panelsamples_plotted"></a>
<a id="variables-and-properties"></a>
<!-- doc-legacy-anchors:end -->
