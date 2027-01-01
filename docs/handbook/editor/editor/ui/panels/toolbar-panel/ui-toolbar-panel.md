---
kind: class
---

[Editor](../../../../../editor.md) → [User Interface](../../../../user-interface.md) → [toolbar_panel.h](../toolbar-panel.md)

# ui::toolbar_panel
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::ui` |
| Include File Path | `engine/include/conjure/editor/ui/panels/toolbar_panel.h` |
| Source File Path | `engine/src/editor/ui/panels/toolbar_panel.cpp` |
| C++ guides | [The editor](../../../guides/index.md), [The toolbar and the status bar](../../../guides/toolbar-and-status-bar.md), [The workspace UI](../../../guides/workspace-ui.md) |

## Syntax

```cpp
class CONJURE_API toolbar_panel final
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">toolbar_panel();</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Additional constructor overloads have been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~toolbar_panel();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">CURRENT_<wbr>LAYOUT</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"Default"</span></code></td><td>The initial layout, restored by Reset Layout.</td></tr>
<tr><td>public</td><td><code class="signature">LAYOUT_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"layout"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">LAYOUT_<wbr>MENU_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"layouts"</span></code></td><td>The layouts menu under the dropdown and its Reset Layout item.</td></tr>
<tr><td>public</td><td><code class="signature">LAYOUT_<wbr>RESET_<wbr>ITEM</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"layout.reset"</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDefaults</code></td><td><code class="signature"><a href="../../gizmo-controller/ui-gizmo-controller.html">gizmo_controller</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLayouts</code></td><td><code class="signature"><a href="../toolbar-panel.html">layout_menu_state</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">PLAY_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"play.play"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">SNAP_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"snap"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">SNAP_<wbr>STEP_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"snap.step"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">SPACE_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"space"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">STEP_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"play.step"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">STOP_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"play.stop"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">STRIP_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"toolbar"</span></code></td><td>The kit keys of the strip and its controls, as the frame record lists them. The tools are in the toolbar&#x27;s order (Select, Move, Rotate, Scale); the snap step field is recorded under its hidden label (&quot;##<code>snap.step</code>&quot;).</td></tr>
<tr><td>public</td><td><code class="signature">TOOL_KEYS</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>array&lt;<wbr>std::<wbr>string_<wbr>view,<wbr> <span class="mi">4</span>&gt;</code></td><td><code class="signature">{ <span class="s">"tool.select"</span>,<wbr> <span class="s">"tool.move"</span>,<wbr> <span class="s">"tool.rotate"</span>,<wbr> <span class="s">"tool.scale"</span>,<wbr> }</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">WINDOW_NAME</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <span class="k">const</span> <span class="k">char</span> *</code></td><td><code class="signature"><span class="s">"##conjure_<wbr>toolbar"</span></code></td><td>The ImGui window name of the strip.</td></tr>
</tbody>
</table>

## Functions

### Public

#### `draw` {#function-draw}

<div class="function-declaration" id="function-draw-1"><pre><code><span class="k">void</span> draw(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../gizmo-controller/ui-gizmo-controller.html">gizmo_controller</a> *gizmo);</code></pre></div>

<p>Draws the strip across the main viewport, under whatever side bars were submitted before it this frame (the main menu bar). <code>gizmo</code> is the Scene panel&#x27;s, or <code>nullptr</code> while that panel does not exist. Does nothing outside an ImGui frame or without a current kit context.</p>

#### `height` {#function-height}

<div class="function-declaration" id="function-height-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="../../../../../engine/core/types.html#symbol-f32">f32</a> height() <span class="k">noexcept</span>;</code></pre></div>

<p>The strip&#x27;s height at the current kit context&#x27;s scale: the <code>MAIN</code> strip (40 px at 100 %) and its 1 px line below. 0 without a current kit context.</p>

### Private

#### `draw_layout` {#function-draw-layout}

<div class="function-declaration" id="function-draw-layout-1"><pre><code><span class="k">void</span> draw_layout(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `draw_play_controls` {#function-draw-play-controls}

<div class="function-declaration" id="function-draw-play-controls-1"><pre><code><span class="k">void</span> draw_play_controls(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-toolbar-strip.html">kit::toolbar_strip</a> &amp;strip);</code></pre></div>

#### `draw_tools` {#function-draw-tools}

<div class="function-declaration" id="function-draw-tools-1"><pre><code><span class="k">void</span> draw_tools(
    <a href="../../gizmo-controller/ui-gizmo-controller.html">gizmo_controller</a> &amp;gizmo,
    <a href="../../../kit/containers/kit-toolbar-strip.html">kit::toolbar_strip</a> &amp;strip,
    <span class="k">bool</span> preview);</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-legacy-anchors:start -->
<a id="function-build-pinned-rows"></a>
<a id="function-build-pinned-rows-1"></a>
<a id="function-draw-contents"></a>
<a id="function-draw-contents-1"></a>
<a id="function-draw-persist"></a>
<a id="function-draw-persist-1"></a>
<a id="function-go-to-pin"></a>
<a id="function-go-to-pin-1"></a>
<a id="function-pinned-rows"></a>
<a id="function-pinned-rows-1"></a>
<a id="function-take-panel-request"></a>
<a id="function-take-panel-request-1"></a>
<a id="function-take-reveal-request"></a>
<a id="function-take-reveal-request-1"></a>
<a id="inheritance-hierarchy"></a>
<!-- doc-legacy-anchors:end -->
