---
kind: header
---

[Editor](../../../../editor.md) → [User Interface](../../../user-interface.md)

# ai_session_panel.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/ui/panels/ai_session_panel.h` |
| C++ guides | [The editor](../../guides/index.md), [The workspace UI](../../guides/workspace-ui.md) |

<p>The AI session panel, drawn with the widget kit alone: an in-process agent session through the protocol server&#x27;s loopback transport, for trying the protocol from inside the editor.</p>

## Structs

| File | Description |
|---|---|
| [`ui::transcript_line`](ai-session-panel/ui-transcript-line.md) | One line of the AI session&#x27;s transcript: the line itself, what it is (&quot;sent&quot;, &quot;response&quot;, &quot;event&quot;, &quot;panel&quot;: the panel&#x27;s own notes) and how serious it is (<code><a href="../../../../engine/core/log.html#symbol-log-level">log_level</a></code>: <code>ERR</code> for a failed response, <code>WARN</code> for a warning event or a note of a failure, a log event&#x27;s own level, <code>INFO</code> otherwise). |

## Classes

| File | Description |
|---|---|
| [`ui::ai_session_panel`](ai-session-panel/ui-ai-session-panel.md) |  |

## Forward Declarations

### `ui::session_view` {#symbol-ui-session-view}

```cpp
class session_view;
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
<a id="ai_session_panel"></a>
<a id="ai_session_panelai_session_panel"></a>
<a id="ai_session_panelai_session_panel_1"></a>
<a id="ai_session_panelappend"></a>
<a id="ai_session_paneldraw_contents"></a>
<a id="ai_session_panelensure_connected"></a>
<a id="ai_session_panelis_connected"></a>
<a id="ai_session_panelmax_transcript_lines"></a>
<a id="ai_session_panelmclient"></a>
<a id="ai_session_panelmconnected"></a>
<a id="ai_session_panelminput"></a>
<a id="ai_session_panelmsent"></a>
<a id="ai_session_panelmtranscript"></a>
<a id="ai_session_panelsend"></a>
<a id="ai_session_panelsent_count"></a>
<a id="ai_session_paneltranscript"></a>
<a id="ai_session_panelupdate"></a>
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
<a id="uiai_session_panel"></a>
<a id="uiai_session_panelai_session_panel"></a>
<a id="uiai_session_panelai_session_panel_1"></a>
<a id="uiai_session_panelappend"></a>
<a id="uiai_session_paneldraw_contents"></a>
<a id="uiai_session_panelensure_connected"></a>
<a id="uiai_session_panelis_connected"></a>
<a id="uiai_session_panelmax_transcript_lines"></a>
<a id="uiai_session_panelmclient"></a>
<a id="uiai_session_panelmconnected"></a>
<a id="uiai_session_panelminput"></a>
<a id="uiai_session_panelmsent"></a>
<a id="uiai_session_panelmtranscript"></a>
<a id="uiai_session_panelsend"></a>
<a id="uiai_session_panelsent_count"></a>
<a id="uiai_session_paneltranscript"></a>
<a id="uiai_session_panelupdate"></a>
<a id="variables-and-properties"></a>
<!-- doc-legacy-anchors:end -->
