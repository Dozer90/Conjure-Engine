---
kind: header
---

[Engine](../../engine.md) → [Engine](../engine.md)

# game_screen.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/engine/game_screen.h` |
| C++ guides | [Engine: the application and the frame](guides/index.md) |

<p>The screen a game draws to, as <code>game_screen_of</code> reports it.</p>

## Structs

| File | Description |
|---|---|
| [`game_picture`](game-screen/game-picture.md) | The game&#x27;s picture where a host shows it: the rectangle it covers in the window, in logical window coordinates (those pointer events carry), and its size in pixels. Without area, the default, no host shows one and the picture is the window&#x27;s framebuffer. |
| [`game_screen`](game-screen/game-screen.md) | The screen a game draws to, as <code>game_screen_of</code> reports it. |

## Functions

### Public

#### `framed_screen` {#function-framed-screen}

<div class="function-declaration" id="function-framed-screen-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">inline</span> <a href="game-screen/game-screen.html">game_screen</a> framed_screen(
    <span class="k">const</span> <a href="game-screen/game-screen.html">game_screen</a> &amp;whole,
    <span class="k">const</span> <a href="aspect-ratio/aspect-ratio.html">aspect_ratio</a> &amp;ratio) <span class="k">noexcept</span>;</code></pre></div>

<p><code>whole</code>, a screen that fills its target, with the picture framed to <code>ratio</code> in it (<code>framed_picture</code>): the smaller size, its corner in the window and in the target, and the same scales and states. <code>whole</code> itself when the picture covers it: a ratio that fills, a target of that shape, and a minimised window.</p>

#### `game_screen_of` {#function-game-screen-of}

<div class="function-declaration" id="function-game-screen-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">inline</span> <a href="game-screen/game-screen.html">game_screen</a> game_screen_of(
    <span class="k">const</span> <a href="../platform/window/window.html">platform::window</a> *window) <span class="k">noexcept</span>;</code></pre></div>

<p>The screen of <code>window</code>: its framebuffer in pixels (0 x 0 while minimised), <code>content_scale()</code>, the UI scale of the monitor under the window centre (<code>position()</code> + <code>window_size()</code> / 2, see <code>monitor_ui_scale</code>) and the focus, minimised and fullscreen states. A <code>null</code> window gives a default <code><a href="game-screen/game-screen.html">game_screen</a></code> (0 x 0, scales 1, every state <code>false</code>). On a backend that cannot learn the window position (glfw on Wayland), <code>position()</code> is the last one requested, so the UI scale can be another monitor&#x27;s than the one showing the window. Main thread only, like every window call.</p>

<div class="function-declaration" id="function-game-screen-of-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">inline</span> <a href="game-screen/game-screen.html">game_screen</a> game_screen_of(
    <span class="k">const</span> <a href="../platform/window/window.html">platform::window</a> *window,
    <span class="k">const</span> <a href="game-screen/game-picture.html">game_picture</a> &amp;picture) <span class="k">noexcept</span>;</code></pre></div>

<p>The screen of <code>window</code> whose game picture is <code>picture</code>: its size, corner and scale come from the picture, the UI scale and the states from the window. While the window is minimised only the size is 0 x 0, so a point keeps its place in the picture. For a picture without area it is <code><a href="#function-game-screen-of-1">game_screen_of</a>(window)</code>.</p>

#### `monitor_ui_scale` {#function-monitor-ui-scale}

<div class="function-declaration" id="function-monitor-ui-scale-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">inline</span> <a href="../core/types.html#symbol-f32">f32</a> monitor_ui_scale(
    std::span&lt;<span class="k">const</span> <a href="../platform/monitor/monitor-info.html">platform::monitor_info</a>&gt; monitors,
    <a href="../core/math/glm-types.html#symbol-ivec2">math::ivec2</a> point) <span class="k">noexcept</span>;</code></pre></div>

<p>The UI scale (<code>contentScale.y</code>) of the first monitor whose bounds contain <code>point</code>: the rectangle from <code>monitor_info::position</code> spanning currentMode&#x27;s width and height, in the virtual desktop coordinates that <code>window::position()</code> uses (screen coordinates: pixels, points on macOS). The bounds are used, not the work area, because a point over a task bar still belongs to its monitor. A monitor whose current mode is 0 x 0 contains nothing. When no monitor contains the point, the primary monitor&#x27;s scale (the first monitor&#x27;s when none is marked primary); 1 when there are no monitors or the scale found is not a positive finite number.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
