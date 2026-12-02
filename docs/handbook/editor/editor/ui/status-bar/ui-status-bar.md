---
kind: class
---

[Editor](../../../../editor.md) → [User Interface](../../../user-interface.md) → [status_bar.h](../status-bar.md)

# ui::status_bar
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::ui` |
| Include File Path | `engine/include/conjure/editor/ui/status_bar.h` |
| Source File Path | `engine/src/editor/ui/status_bar.cpp` |
| API ↗ | [The editor](../../../../../api/editor/index.md), [The toolbar and the status bar](../../../../../api/editor/toolbar-and-status-bar.md), [The workspace UI](../../../../../api/editor/workspace-ui.md) |

## Syntax

```cpp
class CONJURE_API status_bar final
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">status_bar();</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Additional constructor overloads have been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~status_bar();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">FPS_FRAMES</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">60</span></code></td><td>How many of the latest frames the fps segment averages.</td></tr>
<tr><td>private</td><td><code class="signature">mAdapter</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Adapter<wbr>Known</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mAgents</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mBackend</code></td><td><code class="signature">std::string_view</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mListening</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSegments</code></td><td><code class="signature">std::<wbr>array&lt;<wbr>std::<wbr>string,<wbr> static_<wbr>cast&lt;<wbr><a href="../../../../engine/core/types.html#symbol-usize">usize</a>&gt;(status_<wbr>segment::<wbr>COUNT)&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">STRIP_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"status"</span></code></td><td>The kit key of the strip in the frame record (its segments are <code>LABEL</code> items inside it).</td></tr>
<tr><td>public</td><td><code class="signature">WINDOW_NAME</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <span class="k">const</span> <span class="k">char</span> *</code></td><td><code class="signature"><span class="s">"##conjure_<wbr>status"</span></code></td><td>The ImGui window name of the strip.</td></tr>
</tbody>
</table>

## Functions

### Public

#### `agents` {#function-agents}

<div class="function-declaration" id="function-agents-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-usize">usize</a> agents() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The agents the last <code><a href="#function-refresh-1">refresh</a>()</code> found connected (<code>protocol_server::agent_count</code>; 0 without a server).</p>

#### `draw` {#function-draw}

<div class="function-declaration" id="function-draw-1"><pre><code><span class="k">void</span> draw(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>Refreshes the texts and draws the strip across the bottom of the main viewport. Does nothing outside an ImGui frame; refreshes without painting when no kit context is current.</p>

#### `height` {#function-height}

<div class="function-declaration" id="function-height-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="../../../../engine/core/types.html#symbol-f32">f32</a> height() <span class="k">noexcept</span>;</code></pre></div>

<p>The strip&#x27;s height at the current kit context&#x27;s scale (24 px at 100 %). 0 without a current kit context.</p>

#### `listening` {#function-listening}

<div class="function-declaration" id="function-listening-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> listening() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when the last <code><a href="#function-refresh-1">refresh</a>()</code> found the AI protocol server listening on a TCP port.</p>

#### `online` {#function-online}

<div class="function-declaration" id="function-online-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> online() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when the last <code><a href="#function-refresh-1">refresh</a>()</code> found the AI protocol reachable by an agent, so the AI port segment exists, led by its online dot: the TCP port listens, or an agent (a stdio one) is connected.</p>

#### `refresh` {#function-refresh}

<div class="function-declaration" id="function-refresh-1"><pre><code><span class="k">void</span> refresh(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>Rebuilds every segment&#x27;s text from the context (<code><a href="#function-draw-1">draw</a>()</code> calls it first).</p>

#### `segment` {#function-segment}

<div class="function-declaration" id="function-segment-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string_view segment(
    <a href="../status-bar.html#symbol-ui-status-segment">status_segment</a> which) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The text of a segment as the last <code><a href="#function-refresh-1">refresh</a>()</code> built it (&quot;&quot; for <code>COUNT</code>).</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
