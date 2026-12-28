---
kind: class
---

[Engine](../../../engine.md) → [Engine](../../engine.md) → [imgui_layer.h](../imgui-layer.md)

# imgui_layer
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::engine` |
| Include File Path | `engine/include/conjure/engine/imgui_layer.h` |
| Source File Path | `engine/src/engine/imgui_layer.cpp` |
| C++ guides | [The frame, layers and time](../guides/frame-layers-and-time.md), [Engine: the application and the frame](../guides/index.md) |

## Syntax

```cpp
class CONJURE_API imgui_layer final : public layer
```

## Inheritance Hierarchy


[`layer`](../layer/layer.md) → `imgui_layer`

## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">imgui_layer();</code></td><td></td></tr>
</tbody>
</table>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~imgui_layer() <span class="k">override</span>;</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mButtonsDown</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mClipboard</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mContext</code></td><td><code class="signature"><a href="../imgui-layer.html">ImGuiContext</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFocused</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFrameOpen</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mGamePicture</code></td><td><code class="signature"><a href="../../core/math/rect/rect.html">math::rect</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mGameWindow</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mGesture</code></td><td><code class="signature"><a href="../imgui-layer.html#symbol-imgui-layer-mouse-gesture">mouse_gesture</a></code></td><td><code class="signature">mouse_<wbr>gesture::<wbr>EDITOR</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Had<wbr>Game<wbr>Window</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mHasPointer</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mHeld</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="../../platform/event.html#symbol-event">platform::<wbr>event</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mHidCursor</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mKeyClaim</code></td><td><code class="signature">std::<wbr>function&lt;<wbr><span class="k">bool</span>(<span class="k">const</span> <a href="../../platform/event/key-event.html">platform::<wbr>key_<wbr>event</a> &amp;)&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMovePassed</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Place<wbr>Pointer</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Pointer<wbr>Moved</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPointerX</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPointerY</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Sent<wbr>Game<wbr>Leave</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mStats</code></td><td><code class="signature"><a href="imgui-layer-stats.html">imgui_layer_stats</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Unfocused<wbr>Move</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mWindow</code></td><td><code class="signature"><a href="../../platform/window/window.html">platform::window</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `clipboard_text` {#function-clipboard-text}

<div class="function-declaration" id="function-clipboard-text-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <span class="k">char</span> *clipboard_text();</code></pre></div>

<p>The platform clipboard as ImGui reads it (the string stays valid until the next call).</p>

#### `context` {#function-context}

<div class="function-declaration" id="function-context-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../imgui-layer.html">ImGuiContext</a> *context() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The context this layer owns (<code>nullptr</code> before <code>on_attach</code> / after <code>on_detach</code>).</p>

#### `is_frame_open` {#function-is-frame-open}

<div class="function-declaration" id="function-is-frame-open-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_frame_open() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True between <code>on_frame_begin</code> and <code>on_imgui_end</code> of the current frame.</p>

#### `on_attach` {#function-on-attach}

<div class="function-declaration" id="function-on-attach-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; on_attach(
    <a href="../engine-context/engine-context.html">engine_context</a> &amp;context) <span class="k">override</span>;</code></pre></div>

<p>Creates the context, builds the default font atlas, sizes the display from the window, wires the clipboard to the platform window and has the renderer&#x27;s ImGui backend, when there is one, declare itself in the new context (<code>renderer::imgui_renderer::attach_to_current_context</code>).</p>

#### `on_detach` {#function-on-detach}

<div class="function-declaration" id="function-on-detach-1"><pre><code><span class="k">void</span> on_detach(
    <a href="../engine-context/engine-context.html">engine_context</a> &amp;context) <span class="k">override</span>;</code></pre></div>

<p>Destroys the context.</p>

#### `on_event` {#function-on-event}

<div class="function-declaration" id="function-on-event-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> on_event(
    <a href="../engine-context/engine-context.html">engine_context</a> &amp;context,
    <span class="k">const</span> <a href="../../platform/event.html#symbol-event">platform::event</a> &amp;event) <span class="k">override</span>;</code></pre></div>

<p>Forwards keys, text, mouse, scroll and focus to the ImGui IO. Mouse events are consumed while ImGui wants the mouse, except as <code>set_game_mouse_area</code> describes. Key and text events are consumed while it wants the keyboard, as are presses named by <code>set_key_claim</code>. Key and mouse-button releases and window events are never consumed, so nothing pressed before ImGui took capture stays down in the engine&#x27;s input state. A button press that arrives with a pointer jump ImGui has not applied yet (a pen, a touch screen or a remote desktop moves and presses in one message pump) is held back from ImGui, with every event behind it in order, until a frame opens with that jump applied: ImGui hovers the item under the pointer for one frame before the press, as items that allow overlap need. The engine&#x27;s own input still gets every event at once. While the window&#x27;s cursor mode is <code>DISABLED</code> and ImGui does not want the mouse, ImGui gets no move, press or scroll: the hidden pointer&#x27;s position is no place on the screen, and stays for ImGui where the game took it.</p>

#### `on_frame_begin` {#function-on-frame-begin}

<div class="function-declaration" id="function-on-frame-begin-1"><pre><code><span class="k">void</span> on_frame_begin(
    <a href="../engine-context/engine-context.html">engine_context</a> &amp;context) <span class="k">override</span>;</code></pre></div>

<p>Updates display size, framebuffer scale and delta time, then <code>ImGui::NewFrame()</code>.</p>

#### `on_imgui_end` {#function-on-imgui-end}

<div class="function-declaration" id="function-on-imgui-end-1"><pre><code><span class="k">void</span> on_imgui_end(
    <a href="../engine-context/engine-context.html">engine_context</a> &amp;context) <span class="k">override</span>;</code></pre></div>

<p><code>ImGui::Render()</code>, the editor cursor update and <code>renderer::set_imgui_draw_data</code> (when a renderer exists).</p>

#### `set_clipboard_text` {#function-set-clipboard-text}

<div class="function-declaration" id="function-set-clipboard-text-1"><pre><code><span class="k">void</span> set_clipboard_text(
    std::string_view text);</code></pre></div>

<p>Writes the platform clipboard (ImGui&#x27;s copy path).</p>

#### `set_game_mouse_area` {#function-set-game-mouse-area}

<div class="function-declaration" id="function-set-game-mouse-area-1"><pre><code><span class="k">void</span> set_game_mouse_area(
    <span class="k">const</span> <a href="../../core/math/rect/rect.html">math::rect</a> &amp;picture) <span class="k">noexcept</span>;</code></pre></div>

<p>During drawing, registers the current window&#x27;s game picture in window coordinates for the next pump. A normal pointer can move and press there before ImGui recognises the hover. An editor window in front still takes the press even if ImGui just gave up capture. The host renews this every frame while playing. Losing the picture cancels an armed UI press.</p>

#### `set_key_claim` {#function-set-key-claim}

<div class="function-declaration" id="function-set-key-claim-1"><pre><code><span class="k">void</span> set_key_claim(
    std::function&lt;<span class="k">bool</span>(<span class="k">const</span> <a href="../../platform/event/key-event.html">platform::key_event</a> &amp;)&gt; claim);</code></pre></div>

<p>Names the key presses (repeats too) that stop at this layer even while ImGui leaves the keyboard to the engine: ImGui gets them, the engine&#x27;s input does not. A host&#x27;s shortcuts over a game that has the keyboard: the editor&#x27;s Stop and Release mouse. Asked for each press; an empty function names none.</p>

#### `stats` {#function-stats}

<div class="function-declaration" id="function-stats-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="imgui-layer-stats.html">imgui_layer_stats</a> &amp;stats() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

### Private

#### `game_takes_mouse` {#function-game-takes-mouse}

<div class="function-declaration" id="function-game-takes-mouse-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> game_takes_mouse(
    <span class="k">bool</span> press) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
