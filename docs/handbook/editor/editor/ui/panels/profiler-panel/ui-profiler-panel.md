---
kind: class
---

[Editor](../../../../../editor.md) → [User Interface](../../../../user-interface.md) → [profiler_panel.h](../profiler-panel.md)

# ui::profiler_panel
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::ui` |
| Include File Path | `engine/include/conjure/editor/ui/panels/profiler_panel.h` |
| Source File Path | `engine/src/editor/ui/panels/profiler_panel.cpp` |
| API ↗ | [The editor](../../../../../../api/editor/index.md), [The workspace UI](../../../../../../api/editor/workspace-ui.md) |

## Syntax

```cpp
class CONJURE_API profiler_panel final : public editor_panel
```

## Inheritance Hierarchy


[`ui::editor_panel`](../../editor-panel/ui-editor-panel.md) → `ui::profiler_panel`

## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">profiler_panel();</code></td><td></td></tr>
</tbody>
</table>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~profiler_panel() <span class="k">override</span>;</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">AVERAGE_<wbr>FRAMES</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">60</span></code></td><td>The frames the average runs over.</td></tr>
<tr><td>public</td><td><code class="signature">FRAME_<wbr>PLOT_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"frame_ms"</span></code></td><td>The key of the frame-time sparkline (tests find it in the kit&#x27;s frame record).</td></tr>
<tr><td>private</td><td><code class="signature">mHistory</code></td><td><code class="signature">std::<wbr>array&lt;<wbr>f32,<wbr> engine::<wbr>frame_<wbr>stats::<wbr>HISTORY_<wbr>SIZE&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPaused</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Samples<wbr>Plotted</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">PAUSE_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"pause"</span></code></td><td>The key of the Pause checkbox in the tool row.</td></tr>
</tbody>
</table>

## Functions

### Public

#### `decorate` {#function-decorate}

<div class="function-declaration" id="function-decorate-1"><pre><code><span class="k">void</span> decorate(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-panel-shell.html">kit::panel_shell</a> &amp;shell) <span class="k">override</span>;</code></pre></div>

<p>Begins the body flush: the property grid keeps its own padding.</p>

#### `draw_contents` {#function-draw-contents}

<div class="function-declaration" id="function-draw-contents-1"><pre><code><span class="k">void</span> draw_contents(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-panel-shell.html">kit::panel_shell</a> &amp;shell) <span class="k">override</span>;</code></pre></div>

#### `paused` {#function-paused}

<div class="function-declaration" id="function-paused-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> paused() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while Pause holds the plot.</p>

#### `phase_label` {#function-phase-label}

<div class="function-declaration" id="function-phase-label-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> std::string_view phase_label(
    <a href="../../../../../engine/core/types.html#symbol-u32">u32</a> phase) <span class="k">noexcept</span>;</code></pre></div>

<p>The sentence-case label of a system phase&#x27;s row (&quot;Fixed update&quot;); &quot;&quot; past the last phase.</p>

#### `samples_plotted` {#function-samples-plotted}

<div class="function-declaration" id="function-samples-plotted-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/types.html#symbol-u32">u32</a> samples_plotted() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The frame times the plot showed when last drawn.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
