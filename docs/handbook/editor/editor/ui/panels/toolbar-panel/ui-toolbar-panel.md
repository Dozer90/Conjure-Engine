---
kind: class
---

[Editor](../../../../../editor.md) → [User Interface](../../../../user-interface.md) → [toolbar_panel.h](../toolbar-panel.md)

# ui::toolbar_panel
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/ui/panels/toolbar_panel.h` |
| Source File Path | `engine/src/editor/ui/panels/toolbar_panel.cpp` |
| API ↗ | [The editor](../../../../../../api/editor/index.md), [The toolbar and the status bar](../../../../../../api/editor/toolbar-and-status-bar.md), [The workspace UI](../../../../../../api/editor/workspace-ui.md) |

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
<tr><td>public</td><td><code class="signature">CURRENT_<wbr>LAYOUT</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"Default"</span></code></td><td>The name of the current layout, which Layout shows: the one layout there is until named layouts exist.</td></tr>
<tr><td>public</td><td><code class="signature">DESTROYED_<wbr>NOTE</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"destroyed in play: skipped at Stop"</span></code></td><td>The note a pin whose entity was destroyed in play shows instead of a value (the Persist panel&#x27;s).</td></tr>
<tr><td>public</td><td><code class="signature">INSPECTOR_<wbr>PANEL</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"inspector"</span></code></td><td>The registry name of the panel a pinned list row brings forward.</td></tr>
<tr><td>public</td><td><code class="signature">LAYOUT_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"layout"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">LAYOUT_<wbr>MENU_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"layouts"</span></code></td><td>The layouts menu Layout opens (a <code><a href="../../../kit/popups/kit-popup-menu.html">kit::popup_menu</a></code> in the strip&#x27;s window under the dropdown) and its row, Reset layout.</td></tr>
<tr><td>public</td><td><code class="signature">LAYOUT_<wbr>RESET_<wbr>ITEM</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"layout.reset"</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDefaults</code></td><td><code class="signature"><a href="../../gizmo-controller/ui-gizmo-controller.html">gizmo_controller</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Panel<wbr>Request</code></td><td><code class="signature">std::string_view</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPinRows</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="../../../kit/popups/kit-list-row.html">kit::<wbr>list_<wbr>row</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPins</code></td><td><code class="signature">std::vector&lt;<a href="ui-toolbar-panel-pinned-pin.html">pinned_pin</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Reveal<wbr>Request</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr><a href="../../../persist-list/persist-entry.html">persist_<wbr>entry</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">PAUSE_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"play.pause"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">PERSIST_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"persist"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">PINNED_<wbr>LIST_<wbr>EMPTY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"Nothing pinned: pin a value with its pin in the Inspector."</span></code></td><td>The one line the pinned list shows without pins: that there are none, and how to make one.</td></tr>
<tr><td>public</td><td><code class="signature">PINNED_<wbr>LIST_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"pinned"</span></code></td><td>The key of the Persist pill&#x27;s pinned list (a <code>kit::popup_list</code> opened in the strip&#x27;s window under the pill); its rows are keyed &quot;row&quot; under their index, as every popup list&#x27;s.</td></tr>
<tr><td>public</td><td><code class="signature">PIVOT_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"pivot"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">PLAY_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"play.play"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">SNAP_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"snap"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">SNAP_<wbr>STEP_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"snap.step"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">STEP_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"play.step"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">STOP_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"play.stop"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">STRIP_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"toolbar"</span></code></td><td>The kit keys of the strip and its controls, as the frame record lists them. The tools are indexed by <code><a href="../../gizmo-controller.html#symbol-ui-gizmo-operation">gizmo_operation</a></code>; the snap step field is recorded under its hidden label (&quot;##<code>snap.step</code>&quot;).</td></tr>
<tr><td>public</td><td><code class="signature">TOOL_KEYS</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>array&lt;<wbr>std::<wbr>string_<wbr>view,<wbr> <span class="mi">4</span>&gt;</code></td><td><code class="signature">{ <span class="s">"tool.move"</span>,<wbr> <span class="s">"tool.rotate"</span>,<wbr> <span class="s">"tool.scale"</span>,<wbr> <span class="s">"tool.all"</span>,<wbr> }</code></td><td></td></tr>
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

#### `pinned_rows` {#function-pinned-rows}

<div class="function-declaration" id="function-pinned-rows-1"><pre><code>[[<span class="na">nodiscard</span>]] std::span&lt;<span class="k">const</span> <a href="../../../kit/popups/kit-list-row.html">kit::list_row</a>&gt; pinned_rows() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The pinned list&#x27;s rows as the last frame with the list open built them, in pin order (empty before the list first opened). Each row&#x27;s views stay valid until the list is drawn open again.</p>

#### `take_panel_request` {#function-take-panel-request}

<div class="function-declaration" id="function-take-panel-request-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string_view take_panel_request() <span class="k">noexcept</span>;</code></pre></div>

<p>The registry name of the panel the toolbar asks to be brought forward since the last call (&quot;&quot; when none), and forgets it: <code>INSPECTOR_PANEL</code> after a pinned list row selected its entity. The workspace calls it after each draw and shows that panel (<code>editor_workspace::show_panel</code>).</p>

#### `take_reveal_request` {#function-take-reveal-request}

<div class="function-declaration" id="function-take-reveal-request-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="../../../persist-list/persist-entry.html">persist_entry</a>&gt; take_reveal_request() <span class="k">noexcept</span>;</code></pre></div>

<p>The pin a pinned list row went to since the last call (nullopt when none), and forgets it: the workspace hands it to the Inspector it brought forward (<code>inspector_panel::reveal_pin</code>), which scrolls to what it keeps and lights it. Set with the panel request, never for a pin whose entity is gone.</p>

### Private

#### `build_pinned_rows` {#function-build-pinned-rows}

<div class="function-declaration" id="function-build-pinned-rows-1"><pre><code><span class="k">void</span> build_pinned_rows(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `draw_layout` {#function-draw-layout}

<div class="function-declaration" id="function-draw-layout-1"><pre><code><span class="k">void</span> draw_layout(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `draw_persist` {#function-draw-persist}

<div class="function-declaration" id="function-draw-persist-1"><pre><code><span class="k">void</span> draw_persist(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `draw_play_controls` {#function-draw-play-controls}

<div class="function-declaration" id="function-draw-play-controls-1"><pre><code><span class="k">void</span> draw_play_controls(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-toolbar-strip.html">kit::toolbar_strip</a> &amp;strip);</code></pre></div>

#### `draw_tools` {#function-draw-tools}

<div class="function-declaration" id="function-draw-tools-1"><pre><code><span class="k">void</span> draw_tools(
    <a href="../../gizmo-controller/ui-gizmo-controller.html">gizmo_controller</a> &amp;gizmo,
    <a href="../../../kit/containers/kit-toolbar-strip.html">kit::toolbar_strip</a> &amp;strip);</code></pre></div>

#### `go_to_pin` {#function-go-to-pin}

<div class="function-declaration" id="function-go-to-pin-1"><pre><code><span class="k">void</span> go_to_pin(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../../../engine/core/types.html#symbol-usize">usize</a> index);</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-legacy-anchors:start -->
<a id="function-draw-contents"></a>
<a id="function-draw-contents-1"></a>
<a id="inheritance-hierarchy"></a>
<!-- doc-legacy-anchors:end -->
