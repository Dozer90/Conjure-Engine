---
kind: struct
---

[Engine](../../../engine.md) → [Engine](../../engine.md) → [ui_event_router.h](../ui-event-router.md)

# game_ui_surface
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::engine` |
| Include File Path | `engine/include/conjure/engine/ui_event_router.h` |
| Source File Path | `engine/src/engine/ui_event_router.cpp` |
| C++ guides | [The frame, layers and time](../guides/frame-layers-and-time.md), [Engine: the application and the frame](../guides/index.md) |

## Syntax

```cpp
struct game_ui_surface
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">mode</code></td><td><code class="signature"><a href="../ui-event-router.html#symbol-game-ui-surface-mode">game_ui_surface_mode</a></code></td><td><code class="signature">game_<wbr>ui_<wbr>surface_<wbr>mode::<wbr>WINDOW</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">offset</code></td><td><code class="signature"><a href="../../core/math/glm-types.html#symbol-vec2">math::vec2</a></code></td><td><code class="signature"><a href="../../core/math/glm-types.html#symbol-vec2">math::vec2</a>(<span class="mi">0.0</span>f)</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">picture<wbr>Target</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">surfaceSize</code></td><td><code class="signature"><a href="../../core/math/glm-types.html#symbol-vec2">math::vec2</a></code></td><td><code class="signature"><a href="../../core/math/glm-types.html#symbol-vec2">math::vec2</a>(<span class="mi">0.0</span>f)</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">windowRect</code></td><td><code class="signature"><a href="../../core/math/rect/rect.html">math::rect</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">xAxis</code></td><td><code class="signature"><a href="../../core/math/glm-types.html#symbol-vec2">math::vec2</a></code></td><td><code class="signature"><a href="../../core/math/glm-types.html#symbol-vec2">math::<wbr>vec2</a>(<span class="mi">1.0</span>f,<wbr> <span class="mi">0.0</span>f)</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">yAxis</code></td><td><code class="signature"><a href="../../core/math/glm-types.html#symbol-vec2">math::vec2</a></code></td><td><code class="signature"><a href="../../core/math/glm-types.html#symbol-vec2">math::<wbr>vec2</a>(<span class="mi">0.0</span>f,<wbr> <span class="mi">1.0</span>f)</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `hidden` {#function-hidden}

<div class="function-declaration" id="function-hidden-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="game-ui-surface.html">game_ui_surface</a> hidden() <span class="k">noexcept</span>;</code></pre></div>

<p>The surface of a host that shows no picture this frame.</p>

#### `is_empty` {#function-is-empty}

<div class="function-declaration" id="function-is-empty-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_empty() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when the <code>GAME</code> surface is empty: <code>HIDDEN</code>, or a <code>PICTURE</code> with no area.</p>

#### `to_surface` {#function-to-surface}

<div class="function-declaration" id="function-to-surface-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/math/glm-types.html#symbol-vec2">math::vec2</a> to_surface(
    <a href="../../core/math/glm-types.html#symbol-vec2">math::vec2</a> windowPoint) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>A window point in surface pixels.</p>

## Operator Overloads

### Public

#### `operator==` {#operator-3d--3d}

<div class="function-declaration" id="operator-3d--3d-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> <span class="k">operator</span>==(
    <span class="k">const</span> <a href="game-ui-surface.html">game_ui_surface</a> &amp;) <span class="k">const</span> = <span class="k">default</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
