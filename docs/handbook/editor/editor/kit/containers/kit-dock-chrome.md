---
kind: class
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [containers.h](../containers.md)

# kit::dock_chrome
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/containers.h` |
| Source File Path | `engine/src/editor/kit/containers.cpp` |
| API ↗ | [The editor](../../../../../api/editor/index.md), [The widget kit](../../../../../api/editor/widget-kit.md) |

## Syntax

```cpp
class CONJURE_API dock_chrome final
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">dock_chrome();</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Additional constructor overloads have been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~dock_chrome();</code></td><td>Takes the hooks off the context they are installed on, when it is still alive.</td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mBarHeight</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mContext</code></td><td><code class="signature"><a href="../containers.html">ImGuiContext</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPostHook</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPreHook</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSavedFont</code></td><td><code class="signature"><a href="../containers.html">ImFont</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Saved<wbr>Frame<wbr>Padding</code></td><td><code class="signature"><a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a></code></td><td><code class="signature"><a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a>(<span class="mi">0.0</span>f)</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Saved<wbr>Item<wbr>Inner<wbr>Spacing</code></td><td><code class="signature"><a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a></code></td><td><code class="signature"><a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a>(<span class="mi">0.0</span>f)</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Saved<wbr>Window<wbr>Border<wbr>Size</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Shutdown<wbr>Hook</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSwapped</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mUndocks</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="kit-dock-chrome-pending-undock.html">pending_<wbr>undock</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `bar_height` {#function-bar-height}

<div class="function-declaration" id="function-bar-height-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-f32">f32</a> bar_height() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The bar height NewFrame lays floating nodes out with (<code>TAB_BAR</code> at the last <code>begin_frame</code>&#x27;s scale).</p>

#### `begin_frame` {#function-begin-frame}

<div class="function-declaration" id="function-begin-frame-1"><pre><code><span class="k">void</span> begin_frame();</code></pre></div>

<p>Installs the hooks on the current ImGui context (once; a new context moves them there), turns Ctrl+Tab window switching off on it, and takes the bar height of the current kit context&#x27;s tokens for the next NewFrame. Each frame, inside it, before the dockspace.</p>

#### `close` {#function-close}

<div class="function-declaration" id="function-close-1"><pre><code><span class="k">bool</span> close(
    <span class="k">const</span> <a href="kit-panel-chrome.html">panel_chrome</a> &amp;chrome);</code></pre></div>

<p>Takes a closed panel&#x27;s tab out of its dock node&#x27;s bar at once (ImGui&#x27;s SetTabItemClosed for a docked window): the node lets go of the window at its next update, before it lays its bar out, so no frame shows the tab undecorated (ImGui keeps the tab of a window that stops being begun one more frame, and the chrome paints only panels begun in the frame). The window keeps its dock id, so the panel opens again in its place. Call it once the panel is hidden and its window will not begin again before the next frame (<code><a href="../../ui/editor-workspace/ui-editor-workspace.html">editor_workspace</a></code> does, for every hidden panel, as each frame ends). False, doing nothing, when the window is gone, not docked, or its tab is not in its node&#x27;s bar.</p>

#### `installed` {#function-installed}

<div class="function-declaration" id="function-installed-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> installed() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while the hooks are installed on the current ImGui context.</p>

#### `paint` {#function-paint}

<div class="function-declaration" id="function-paint-1"><pre><code><span class="k">void</span> paint(
    std::span&lt;<span class="k">const</span> <a href="kit-panel-chrome.html">panel_chrome</a> *<span class="k">const</span>&gt; panels) <span class="k">const</span>;</code></pre></div>

<p>Paints the decoration of these panels (those begun this frame with the dock chrome) into their dock hosts&#x27; draw lists and their own: tabs, headers and their actions, the line under each bar, and the header of a panel loose for its undock frame. Records each tab or header as a <code>CONTAINER</code> keyed by its registry name, with its title and badge as text. At the end of the workspace draw, with a current kit context (nothing without one).</p>

#### `undock` {#function-undock}

<div class="function-declaration" id="function-undock-1"><pre><code><span class="k">bool</span> undock(
    <span class="k">const</span> <a href="kit-panel-chrome.html">panel_chrome</a> &amp;chrome);</code></pre></div>

<p>Takes the panel&#x27;s window out of its dock node into a floating node of its own (the tab context menu&#x27;s Undock): ImGui undocks it at the next NewFrame, as large as it was (at most 90 % of the work area, ImGui&#x27;s rule), and the chrome then moves its corner one bar height (<code>TAB_BAR</code>) right and down from where it was docked, as far as the main viewport&#x27;s work area holds the window, so the node it left shows behind it. False, doing nothing, when the window is gone or undocking would not take it out of a node (alone in a floating node, or loose: <code>panel_chrome::can_undock()</code> says so for the last begin). Inside a frame, on the context <code><a href="#function-begin-frame-1">begin_frame</a>()</code> installed the hooks on (elsewhere the window undocks in place).</p>

### Private

#### `place_undocked` {#function-place-undocked}

<div class="function-declaration" id="function-place-undocked-1"><pre><code><span class="k">void</span> place_undocked();</code></pre></div>

#### `release` {#function-release}

<div class="function-declaration" id="function-release-1"><pre><code><span class="k">void</span> release() <span class="k">noexcept</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
