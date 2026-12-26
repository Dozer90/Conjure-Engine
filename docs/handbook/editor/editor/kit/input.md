---
kind: header
---

[Editor](../../../editor.md) → [Widget Kit](../../widget-kit.md)

# input.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/kit/input.h` |
| C++ guides | [The editor](../guides/index.md), [The widget kit](../guides/widget-kit.md) |

<p>The pointer and the keyboard as the current ImGui frame sees them, for the surfaces that read more than a <code><a href="widget/kit-widget-scope.html">widget_scope</a></code> reports: a picture that orbits, pans and zooms a camera under a drag or the wheel, picks with a modifier held, and takes single-key tools while the pointer is over it (the Scene view). A <code><a href="widget/kit-widget-scope.html">widget_scope</a></code> still decides who has the pointer (hovered, held, pressed); these say what the pointer and the keys did. <code>focus_window()</code>, <code>capture_input()</code> and <code>leave_input_to_engine()</code> decide which panel or game gets input: nothing here claims a key, an item or a route (<code>kit::shortcut</code> does that).</p>

## Enumerations

### `kit::mouse_button` {#symbol-kit-mouse-button}

```cpp
enum class mouse_button : u8 {
    LEFT = 0,
    RIGHT,
    MIDDLE
};
```

A mouse button.

## Functions

### Public

#### `kit::application_focus_lost` {#function-kit-application-focus-lost}

<div class="function-declaration" id="function-kit-application-focus-lost-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> application_focus_lost() <span class="k">noexcept</span>;</code></pre></div>

<p>True in the frame the application lost the keyboard to another one: every key and button counts as released then, which ends a drag that should be given up instead. False without a context.</p>

#### `kit::capture_input` {#function-kit-capture-input}

<div class="function-declaration" id="function-kit-capture-input-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> capture_input();</code></pre></div>

<p>Keep keys and both wheel axes with the drag while it owns the pointer.</p>

#### `kit::claim_alt_drag` {#function-kit-claim-alt-drag}

<div class="function-declaration" id="function-kit-claim-alt-drag-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> claim_alt_drag();</code></pre></div>

<p>Consume Alt as part of a drag so its release does not activate the menu bar.</p>

#### `kit::finish_text_input` {#function-kit-finish-text-input}

<div class="function-declaration" id="function-kit-finish-text-input-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> finish_text_input();</code></pre></div>

<p>Yield the active text edit to a pointer press in a different panel.</p>

#### `kit::focus_window` {#function-kit-focus-window}

<div class="function-declaration" id="function-kit-focus-window-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> focus_window() <span class="k">noexcept</span>;</code></pre></div>

<p>Gives the current window the keyboard focus, as a press in it does, for a press ImGui does not see (<code><a href="../../../engine/engine/imgui-layer/imgui-layer.html">engine::imgui_layer</a></code> keeps a hidden, held cursor&#x27;s from it). Nothing outside a window.</p>

#### `kit::frame_is_open` {#function-kit-frame-is-open}

<div class="function-declaration" id="function-kit-frame-is-open-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> frame_is_open() <span class="k">noexcept</span>;</code></pre></div>

<p>True while an ImGui frame is open on the current context (NewFrame has run and Render or EndFrame has not) and its font atlas is built: the only time a surface may draw, since drawing outside it corrupts ImGui&#x27;s state. False without a context.</p>

#### `kit::frame_seconds` {#function-kit-frame-seconds}

<div class="function-declaration" id="function-kit-frame-seconds-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a> frame_seconds() <span class="k">noexcept</span>;</code></pre></div>

<p>The UI frame&#x27;s duration in real seconds, independent of play speed. Zero without a context.</p>

#### `kit::framebuffer_scale` {#function-kit-framebuffer-scale}

<div class="function-declaration" id="function-kit-framebuffer-scale-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> framebuffer_scale() <span class="k">noexcept</span>;</code></pre></div>

<p>How many framebuffer pixels one screen pixel spans on each axis (ImGui&#x27;s DisplayFramebufferScale: 1 on Windows, 2 on a Retina display); (1, 1) without a context, and any axis that is not a positive finite number counts as 1.</p>

#### `kit::key_chord_pressed` {#function-kit-key-chord-pressed}

<div class="function-declaration" id="function-kit-key-chord-pressed-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> key_chord_pressed( <a href="../../../engine/platform/key.html#symbol-key">platform::key</a> key, <a href="../../../engine/platform/key.html#symbol-key-modifier-flags">platform::key_modifier_flags</a> modifiers = platform::key_modifier_flags::NONE ) <span class="k">noexcept</span>;</code></pre></div>

<p>True in the frame the key went down with exactly these modifiers held (<code>CAPS_LOCK</code> and <code>NUM_LOCK</code> are ignored), never at the repeat rate: a single-key tool (W, E, R) that a modifier turns into someone else&#x27;s shortcut. No route is claimed or honoured. False for a key ImGui has none for and without a context.</p>

#### `kit::key_down` {#function-kit-key-down}

<div class="function-declaration" id="function-kit-key-down-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> key_down(<a href="../../../engine/platform/key.html#symbol-key">platform::key</a> key) <span class="k">noexcept</span>;</code></pre></div>

<p>True on every frame while the key is held, independent of key repeat.</p>

#### `kit::key_pressed` {#function-kit-key-pressed}

<div class="function-declaration" id="function-kit-key-pressed-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> key_pressed(<a href="../../../engine/platform/key.html#symbol-key">platform::key</a> key, <span class="k">bool</span> repeat = false) <span class="k">noexcept</span>;</code></pre></div>

<p>True in the frame the key (the engine&#x27;s key vocabulary, as <code>kit::shortcut</code> takes it) went down, whatever the modifiers, and, with <code>repeat</code>, at the key-repeat rate while it is held. No route is claimed or honoured, so the caller decides whose key it is (a window under the pointer, no text field editing). False for a key ImGui has none for and without a context.</p>

#### `kit::leave_input_to_engine` {#function-kit-leave-input-to-engine}

<div class="function-declaration" id="function-kit-leave-input-to-engine-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> leave_input_to_engine(<span class="k">bool</span> mouse, <span class="k">bool</span> keyboard) <span class="k">noexcept</span>;</code></pre></div>

<p>Leaves the next frame&#x27;s mouse events (with <code>mouse</code>) and keyboard events (with <code>keyboard</code>) to the engine: ImGui keeps seeing them, so the editor&#x27;s shortcuts and hovers still work, but does not claim them (its WantCaptureMouse and WantCaptureKeyboard are <code>false</code> from the next frame on, ImGui&#x27;s SetNextFrameWantCapture*), so the engine&#x27;s input, and the game playing in the Game view, receives them. Called in every frame the events are to go to the engine; a frame that does not call it lets ImGui claim them again. Nothing for <code>false</code>, and nothing without a context.</p>

#### `kit::modifiers_held` {#function-kit-modifiers-held}

<div class="function-declaration" id="function-kit-modifiers-held-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/platform/key.html#symbol-key-modifier-flags">platform::key_modifier_flags</a> modifiers_held() <span class="k">noexcept</span>;</code></pre></div>

<p>The modifiers held this frame (<code>CONTROL</code>, <code>SHIFT</code>, <code>ALT</code>, <code>SUPER</code>; <code>CONTROL</code> is Cmd on macOS, as ImGui swaps them there); <code>NONE</code> without a context.</p>

#### `kit::mouse_clicked` {#function-kit-mouse-clicked}

<div class="function-declaration" id="function-kit-mouse-clicked-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> mouse_clicked(<a href="input.html#symbol-kit-mouse-button">mouse_button</a> button) <span class="k">noexcept</span>;</code></pre></div>

<p>True in the frame the button went down; <code>false</code> without a context.</p>

#### `kit::mouse_delta` {#function-kit-mouse-delta}

<div class="function-declaration" id="function-kit-mouse-delta-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> mouse_delta() <span class="k">noexcept</span>;</code></pre></div>

<p>How far the pointer moved since the last frame, in screen pixels; zero while it is nowhere, in the frame it came back, and without a context.</p>

#### `kit::mouse_down` {#function-kit-mouse-down}

<div class="function-declaration" id="function-kit-mouse-down-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> mouse_down(<a href="input.html#symbol-kit-mouse-button">mouse_button</a> button) <span class="k">noexcept</span>;</code></pre></div>

<p>True while the button is held; <code>false</code> without a context.</p>

#### `kit::mouse_drag_threshold` {#function-kit-mouse-drag-threshold}

<div class="function-declaration" id="function-kit-mouse-drag-threshold-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a> mouse_drag_threshold() <span class="k">noexcept</span>;</code></pre></div>

<p>How far the pointer has to move from a press, in screen pixels, before <code>mouse_dragging</code> calls it a drag; 0 without a context.</p>

#### `kit::mouse_dragging` {#function-kit-mouse-dragging}

<div class="function-declaration" id="function-kit-mouse-dragging-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> mouse_dragging(<a href="input.html#symbol-kit-mouse-button">mouse_button</a> button) <span class="k">noexcept</span>;</code></pre></div>

<p>True while the button is held and the pointer has moved past ImGui&#x27;s drag threshold since it went down; <code>false</code> without a context.</p>

#### `kit::mouse_position` {#function-kit-mouse-position}

<div class="function-declaration" id="function-kit-mouse-position-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::optional&lt;<a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a>&gt; mouse_position() <span class="k">noexcept</span>;</code></pre></div>

<p>Where the pointer is, in screen pixels; nullopt while it is nowhere (outside every window of the application, or before the platform reported a position) and without an ImGui context.</p>

#### `kit::mouse_released` {#function-kit-mouse-released}

<div class="function-declaration" id="function-kit-mouse-released-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> mouse_released(<a href="input.html#symbol-kit-mouse-button">mouse_button</a> button) <span class="k">noexcept</span>;</code></pre></div>

<p>True in the frame the button went up, even while a drag payload is still present. False without a context.</p>

#### `kit::mouse_wheel` {#function-kit-mouse-wheel}

<div class="function-declaration" id="function-kit-mouse-wheel-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a> mouse_wheel() <span class="k">noexcept</span>;</code></pre></div>

<p>The vertical wheel this frame, in notches (positive away from the user); zero without a context.</p>

#### `kit::restore_pointer` {#function-kit-restore-pointer}

<div class="function-declaration" id="function-kit-restore-pointer-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> restore_pointer(<a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> position);</code></pre></div>

<p>Queue the visible pointer after the platform releases a relative mouse lock.</p>

#### `kit::text_input_active` {#function-kit-text-input-active}

<div class="function-declaration" id="function-kit-text-input-active-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> text_input_active() <span class="k">noexcept</span>;</code></pre></div>

<p>True while a text field has the keyboard (ImGui&#x27;s WantTextInput, as of the last frame&#x27;s end): typed letters are text then, never single-key tools. False without a context.</p>

#### `kit::to_string` {#function-kit-to-string}

<div class="function-declaration" id="function-kit-to-string-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view to_string(<a href="input.html#symbol-kit-mouse-button">mouse_button</a> button) <span class="k">noexcept</span>;</code></pre></div>

<p>&quot;left&quot;, &quot;right&quot;, &quot;middle&quot;; &quot;&quot; outside the enumeration.</p>

#### `kit::window_focused` {#function-kit-window-focused}

<div class="function-declaration" id="function-kit-window-focused-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> window_focused() <span class="k">noexcept</span>;</code></pre></div>

<p>True while the current window, or a window inside it, has the keyboard focus; <code>false</code> outside a window.</p>

#### `kit::window_hovered` {#function-kit-window-hovered}

<div class="function-declaration" id="function-kit-window-hovered-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> window_hovered() <span class="k">noexcept</span>;</code></pre></div>

<p>True while the pointer is over the current window, or a window inside it, and nothing (a popup, a drag of another item) keeps the hover from it; <code>false</code> outside a window.</p>

#### `kit::window_hovered_for_context_press` {#function-kit-window-hovered-for-context-press}

<div class="function-declaration" id="function-kit-window-hovered-for-context-press-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> window_hovered_for_context_press() <span class="k">noexcept</span>;</code></pre></div>

<p>True over the current window even when a non-modal menu blocks hover. A surface can recognize the press that dismisses the menu before a drag leaves the window. False over the menu itself, a child or another window, while a modal is open or another item blocks hover, and outside a window.</p>

#### `kit::window_takes_drop` {#function-kit-window-takes-drop}

<div class="function-declaration" id="function-kit-window-takes-drop-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> window_takes_drop() <span class="k">noexcept</span>;</code></pre></div>

<p>True when files dropped on the editor window now land on the current window: the pointer is over it, or a window inside it, and no popup is open anywhere (a menu, a context menu or a dialog takes the drop away). Unlike <code>window_hovered</code>, an active item elsewhere (a text field still being edited, the Assets filter) does not keep the hover away: a drop from another application ends no edit. False outside a window.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
