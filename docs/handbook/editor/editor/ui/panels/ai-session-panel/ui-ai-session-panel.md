---
kind: class
---

[Editor](../../../../../editor.md) → [User Interface](../../../../user-interface.md) → [ai_session_panel.h](../ai-session-panel.md)

# ui::ai_session_panel
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::ui` |
| Include File Path | `engine/include/conjure/editor/ui/panels/ai_session_panel.h` |
| Source File Path | `engine/src/editor/ui/panels/ai_session_panel.cpp` |
| C++ guides | [The editor](../../../guides/index.md), [The workspace UI](../../../guides/workspace-ui.md) |

## Syntax

```cpp
class CONJURE_API ai_session_panel final : public editor_panel
```

## Inheritance Hierarchy


[`ui::editor_panel`](../../editor-panel/ui-editor-panel.md) → `ui::ai_session_panel`

## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">ai_session_panel();</code></td><td></td></tr>
</tbody>
</table>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~ai_session_panel() <span class="k">override</span>;</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">COPY_<wbr>LINE_<wbr>ITEM</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"copy_line"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">EVENT_KIND</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"event"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">LINE_<wbr>MENU_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"line_menu"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">MAX_<wbr>TRANSCRIPT_<wbr>LINES</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">500</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mClient</code></td><td><code class="signature"><a href="../../../protocol/loopback-transport/loopback-client.html">loopback_client</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mConnected</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDetails</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFooterStart</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mInput</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPortFile</code></td><td><code class="signature">std::filesystem::path</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPortText</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRefocus</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSent</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSetup</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTranscript</code></td><td><code class="signature">std::<wbr>deque&lt;<wbr><a href="ui-transcript-line.html">transcript_<wbr>line</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mView</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../ai-session-panel.html">session_<wbr>view</a>&gt;</code></td><td>—</td><td></td></tr>
<tr><td>public</td><td><code class="signature">NO_<wbr>SERVER_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"no_server"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">PANEL_KIND</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"panel"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">REQUEST_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"request"</span></code></td><td>The keys of the panel&#x27;s kit widgets (tests and automation find them in the frame record): the request field (its edit&#x27;s id is <code>kit::field_id(REQUEST_KEY)</code>), Send, the transcript and the empty state shown without a protocol server.</td></tr>
<tr><td>public</td><td><code class="signature">RESPONSE_<wbr>KIND</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"response"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">SEND_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"send"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">SENT_KIND</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"sent"</span></code></td><td>The kinds of transcript lines.</td></tr>
<tr><td>public</td><td><code class="signature">TRANSCRIPT_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"transcript"</span></code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `classify_received` {#function-classify-received}

<div class="function-declaration" id="function-classify-received-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="ui-transcript-line.html">transcript_line</a> classify_received(
    std::string text);</code></pre></div>

<p>A line the server sent, as the transcript shows it: a response (<code>ERR</code> when it failed, &quot;ok&quot;: <code>false</code>), an event (<code>WARN</code> for a warning event, a log event at its data&#x27;s level, <code>INFO</code> otherwise), or, for a line that is neither, a response at <code>INFO</code>. Pure.</p>

#### `decorate` {#function-decorate}

<div class="function-declaration" id="function-decorate-1"><pre><code><span class="k">void</span> decorate(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-panel-shell.html">kit::panel_shell</a> &amp;shell) <span class="k">override</span>;</code></pre></div>

<p>The tab&#x27;s connected dot while an agent is connected to the editor (the status bar&#x27;s agents). The body begins at the window&#x27;s edges (<code>kit::panel_shell::set_flush</code>): the strip and the transcript run across the panel.</p>

#### `draw_contents` {#function-draw-contents}

<div class="function-declaration" id="function-draw-contents-1"><pre><code><span class="k">void</span> draw_contents(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-panel-shell.html">kit::panel_shell</a> &amp;shell) <span class="k">override</span>;</code></pre></div>

#### `is_connected` {#function-is-connected}

<div class="function-declaration" id="function-is-connected-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_connected() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `send` {#function-send}

<div class="function-declaration" id="function-send-1"><pre><code><span class="k">void</span> send(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    std::string_view line);</code></pre></div>

<p>Sends one request line through the loopback client (connecting on first use).</p>

#### `sent_count` {#function-sent-count}

<div class="function-declaration" id="function-sent-count-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/types.html#symbol-u32">u32</a> sent_count() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `transcript` {#function-transcript}

<div class="function-declaration" id="function-transcript-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::deque&lt;<a href="ui-transcript-line.html">transcript_line</a>&gt; &amp;transcript() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `update` {#function-update}

<div class="function-declaration" id="function-update-1"><pre><code><span class="k">void</span> update(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context) <span class="k">override</span>;</code></pre></div>

### Private

#### `append` {#function-append}

<div class="function-declaration" id="function-append-1"><pre><code><span class="k">void</span> append(
    <a href="ui-transcript-line.html">transcript_line</a> line);</code></pre></div>

#### `ensure_connected` {#function-ensure-connected}

<div class="function-declaration" id="function-ensure-connected-1"><pre><code><span class="k">void</span> ensure_connected(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `note` {#function-note}

<div class="function-declaration" id="function-note-1"><pre><code><span class="k">void</span> note(
    std::string text,
    <a href="../../../../../engine/core/log.html#symbol-log-level">core::log_level</a> level);</code></pre></div>

#### `update_footer` {#function-update-footer}

<div class="function-declaration" id="function-update-footer-1"><pre><code><span class="k">void</span> update_footer(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
