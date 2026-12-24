---
kind: struct
---

[Engine](../../../engine.md) → [Engine](../../engine.md) → [game_screen.h](../game-screen.md)

# game_picture
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::engine` |
| Include File Path | `engine/include/conjure/engine/game_screen.h` |
| Source File Path | N/A |
| C++ guides | [Engine: the application and the frame](../guides/index.md) |

## Syntax

```cpp
struct game_picture
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">framed</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">pixels</code></td><td><code class="signature"><a href="../../core/math/glm-types.html#symbol-uvec2">math::uvec2</a></code></td><td><code class="signature"><a href="../../core/math/glm-types.html#symbol-uvec2">math::uvec2</a>(<span class="mi">0</span>)</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">windowRect</code></td><td><code class="signature"><a href="../../core/math/rect/rect.html">math::rect</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `has_area` {#function-has-area}

<div class="function-declaration" id="function-has-area-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> has_area() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `over` {#function-over}

<div class="function-declaration" id="function-over-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="game-picture.html">game_picture</a> over(
    <span class="k">const</span> <a href="../../platform/window/window.html">platform::window</a> *window,
    <a href="../../core/math/glm-types.html#symbol-uvec2">math::uvec2</a> pixels);</code></pre></div>

<p>A picture of <code>pixels</code> that covers all of <code>window</code>. Without a window, and in one that has no size, a point maps to the pixel of the same number.</p>

## Operator Overloads

### Public

#### `operator==` {#operator-3d--3d}

<div class="function-declaration" id="operator-3d--3d-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> <span class="k">operator</span>==(
    <span class="k">const</span> <a href="game-picture.html">game_picture</a> &amp;) <span class="k">const</span> = <span class="k">default</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
