---
kind: class
---

[Editor](../../../../../editor.md) → [User Interface](../../../../user-interface.md) → [game_panel.h](../game-panel.md)

# ui::game_panel
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::ui` |
| Include File Path | `engine/include/conjure/editor/ui/panels/game_panel.h` |
| Source File Path | `engine/src/editor/ui/panels/game_panel.cpp` |
| C++ guides | [The editor](../../../guides/index.md), [The workspace UI](../../../guides/workspace-ui.md) |

## Syntax

```cpp
class CONJURE_API game_panel final : public editor_panel
```

## Inheritance Hierarchy


[`ui::editor_panel`](../../editor-panel/ui-editor-panel.md) → `ui::game_panel`

## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">game_panel();</code></td><td></td></tr>
</tbody>
</table>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~game_panel() <span class="k">override</span>;</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">m<wbr>Drawn<wbr>Since<wbr>Update</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFocusTaken</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Game<wbr>Had<wbr>Input</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mHoldPicture</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mHoverToGame</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Keyboard<wbr>To<wbr>Game</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMouseToGame</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPicture</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../game-panel.html">scene_<wbr>picture</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPictureHeld</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Pictures<wbr>Drawn</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Pressed<wbr>Released</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPreviews</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../game-panel.html">game_<wbr>preview_<wbr>menu</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRectMin</code></td><td><code class="signature"><a href="../../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a></code></td><td><code class="signature"><a href="../../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a>(<span class="mi">0.0</span>f)</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRectSize</code></td><td><code class="signature"><a href="../../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a></code></td><td><code class="signature"><a href="../../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a>(<span class="mi">1.0</span>f)</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Show<wbr>Save<wbr>Warned</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mStatus</code></td><td><code class="signature"><a href="../game-panel.html#symbol-ui-game-view-status">game_view_status</a></code></td><td><code class="signature">game_<wbr>view_<wbr>status::<wbr>NO_<wbr>SCENE</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `decorate` {#function-decorate}

<div class="function-declaration" id="function-decorate-1"><pre><code><span class="k">void</span> decorate(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-panel-shell.html">kit::panel_shell</a> &amp;shell) <span class="k">override</span>;</code></pre></div>

<p>The body begins at the window&#x27;s edges and never scrolls (<code>kit::panel_shell::set_flush</code>, <code>set_scrollable</code>): the picture fills the panel.</p>

#### `draw_contents` {#function-draw-contents}

<div class="function-declaration" id="function-draw-contents-1"><pre><code><span class="k">void</span> draw_contents(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-panel-shell.html">kit::panel_shell</a> &amp;shell) <span class="k">override</span>;</code></pre></div>

#### `pictures_drawn` {#function-pictures-drawn}

<div class="function-declaration" id="function-pictures-drawn-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/types.html#symbol-u64">u64</a> pictures_drawn() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Frames in which the panel showed the game picture: the game camera&#x27;s, or the game UI&#x27;s alone when no camera shows the game. Stays 0 where no ImGui renderer exists to show it (headless, the <code>null</code> device).</p>

#### `rect_min` {#function-rect-min}

<div class="function-declaration" id="function-rect-min-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;rect_min() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The picture&#x27;s rectangle of the last frame (screen pixels).</p>

#### `rect_size` {#function-rect-size}

<div class="function-declaration" id="function-rect-size-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;rect_size() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `request_previews` {#function-request-previews}

<div class="function-declaration" id="function-request-previews-1"><pre><code><span class="k">void</span> request_previews();</code></pre></div>

<p>Opens the shape menu even on a Game tab too narrow for its dropdown.</p>

#### `routes_keyboard_to_game` {#function-routes-keyboard-to-game}

<div class="function-declaration" id="function-routes-keyboard-to-game-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> routes_keyboard_to_game() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when the last frame left the keyboard to the game (playing, panel focused).</p>

#### `routes_mouse_to_game` {#function-routes-mouse-to-game}

<div class="function-declaration" id="function-routes-mouse-to-game-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> routes_mouse_to_game() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when the last frame left the mouse to the game: playing, cursor over the picture or the bars beside it, or a press that began there still held; wherever the cursor is while the game holds it and the panel has focus. Never after Shift+<code>F1</code> or a pause took the mouse of a game that holds it, until a click on the picture.</p>

#### `shown_texture` {#function-shown-texture}

<div class="function-declaration" id="function-shown-texture-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/types.html#symbol-u64">u64</a> shown_texture() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The ImGui texture id of the picture (<code>scene_picture::shown_texture</code>): what the panel draws over its black backdrop while it shows the game picture (the game camera&#x27;s, or the game UI&#x27;s alone when no camera shows the game); 0 while there is none to draw (no ImGui renderer, no target).</p>

#### `skip_contents` {#function-skip-contents}

<div class="function-declaration" id="function-skip-contents-1"><pre><code><span class="k">void</span> skip_contents(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../kit/containers/kit-panel-shell.html">kit::panel_shell</a> &amp;shell) <span class="k">override</span>;</code></pre></div>

<p>Behind another tab, the picture&#x27;s place and size are those it has once its tab shows.</p>

#### `status` {#function-status}

<div class="function-declaration" id="function-status-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../game-panel.html#symbol-ui-game-view-status">game_view_status</a> status() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>What the last frame the panel drew found to show.</p>

#### `toggle_show_on_play` {#function-toggle-show-on-play}

<div class="function-declaration" id="function-toggle-show-on-play-1"><pre><code><span class="k">void</span> toggle_show_on_play(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>Flips and remembers the same preference from the tab bar and its menu.</p>

#### `update` {#function-update}

<div class="function-declaration" id="function-update-1"><pre><code><span class="k">void</span> update(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context) <span class="k">override</span>;</code></pre></div>

<p>Runs every frame, open or not, before the panels draw. Gives the window&#x27;s cursor back to the editor (cursor mode <code>NORMAL</code>) when play leaves <code>PLAYING</code> or the game stops getting the panel&#x27;s input (see the header comment); a game&#x27;s cursor mode stays while the game has the input. Empties the <code>GAME</code> surface when no game runs (editing) or when the panel was not drawn since the last <code><a href="#function-update-1">update</a>()</code>.</p>

#### `views_submitted` {#function-views-submitted}

<div class="function-declaration" id="function-views-submitted-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/types.html#symbol-u64">u64</a> views_submitted() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Frames for which the game camera&#x27;s view was queued with the renderer; 0 without a renderer.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-legacy-anchors:start -->
<a id="function-icon"></a>
<a id="function-icon-1"></a>
<!-- doc-legacy-anchors:end -->
