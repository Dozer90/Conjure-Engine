---
kind: struct
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [layout.h](../layout.md)

# kit::rect
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/layout.h` |
| Source File Path | `engine/src/editor/kit/layout.cpp` |
| API ↗ | [The editor](../../../../../api/editor/index.md), [The widget kit](../../../../../api/editor/widget-kit.md) |

## Syntax

```cpp
struct rect
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">max</code></td><td><code class="signature"><a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a></code></td><td><code class="signature"><a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::<wbr>vec2</a>(<span class="mi">0.0</span>f,<wbr> <span class="mi">0.0</span>f)</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">min</code></td><td><code class="signature"><a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a></code></td><td><code class="signature"><a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::<wbr>vec2</a>(<span class="mi">0.0</span>f,<wbr> <span class="mi">0.0</span>f)</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `at` {#function-at}

<div class="function-declaration" id="function-at-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="kit-rect.html">rect</a> at(
    <span class="k">const</span> <a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;position,
    <span class="k">const</span> <a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;extent) <span class="k">noexcept</span>;</code></pre></div>

<p>A rectangle at <code>position</code> of <code>extent</code>.</p>

#### `centre` {#function-centre}

<div class="function-declaration" id="function-centre-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> centre() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The point halfway between the corners.</p>

#### `contains` {#function-contains}

<div class="function-declaration" id="function-contains-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> contains(
    <span class="k">const</span> <a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;point) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when <code>point</code> lies inside: on or after the top-left corner and before the bottom-right one, which is excluded, so neighbouring rectangles never both contain a point. An empty rectangle contains none.</p>

#### `empty` {#function-empty}

<div class="function-declaration" id="function-empty-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> empty() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when the rectangle has no area it can be drawn in: a width or height at or below 0, or an edge that is not finite (infinite or NaN).</p>

#### `height` {#function-height}

<div class="function-declaration" id="function-height-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-f32">f32</a> height() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The extent along y: <code>max.y</code> - <code>min.y</code> (negative for an inverted rectangle).</p>

#### `inset` {#function-inset}

<div class="function-declaration" id="function-inset-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="kit-rect.html">rect</a> inset(
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> amount) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The rectangle moved inwards by <code>amount</code> on every side (outwards for a negative amount).</p>

<div class="function-declaration" id="function-inset-2"><pre><code>[[<span class="na">nodiscard</span>]] <a href="kit-rect.html">rect</a> inset(
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> horizontal,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> vertical) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The rectangle moved inwards by <code>horizontal</code> on the left and right and <code>vertical</code> at the top and bottom.</p>

#### `size` {#function-size}

<div class="function-declaration" id="function-size-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> size() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The width and the height.</p>

#### `width` {#function-width}

<div class="function-declaration" id="function-width-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-f32">f32</a> width() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The extent along x: <code>max.x</code> - <code>min.x</code> (negative for an inverted rectangle).</p>

## Operator Overloads

### Public

#### `operator==` {#operator-3d--3d}

<div class="function-declaration" id="operator-3d--3d-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> <span class="k">operator</span>==(
    <span class="k">const</span> <a href="kit-rect.html">rect</a> &amp;) <span class="k">const</span> = <span class="k">default</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
