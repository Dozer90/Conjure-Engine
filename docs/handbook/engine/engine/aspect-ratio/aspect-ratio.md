---
kind: struct
---

[Engine](../../../engine.md) → [Engine](../../engine.md) → [aspect_ratio.h](../aspect-ratio.md)

# aspect_ratio
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::engine` |
| Include File Path | `engine/include/conjure/engine/aspect_ratio.h` |
| Source File Path | `engine/src/engine/aspect_ratio.cpp` |
| C++ guides | N/A |

## Syntax

```cpp
struct aspect_ratio
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">height</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">MAX_SIDE</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">10000</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">width</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `fills` {#function-fills}

<div class="function-declaration" id="function-fills-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">constexpr</span> <span class="k">bool</span> fills() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when the picture fills its surface, whatever shape that has.</p>

#### `value` {#function-value}

<div class="function-declaration" id="function-value-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">constexpr</span> <a href="../../core/types.html#symbol-f32">f32</a> value() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>width / height; 0 for one that fills.</p>

## Operator Overloads

### Public

#### `operator==` {#operator-3d--3d}

<div class="function-declaration" id="operator-3d--3d-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> <span class="k">operator</span>==(
    <span class="k">const</span> <a href="aspect-ratio.html">aspect_ratio</a> &amp;) <span class="k">const</span> = <span class="k">default</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
