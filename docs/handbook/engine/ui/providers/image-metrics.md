---
kind: struct
---

[Engine](../../../engine.md) → [Ui](../../ui.md) → [providers.h](../providers.md)

# image_metrics
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::ui` |
| Include File Path | `engine/include/conjure/ui/providers.h` |
| Source File Path | `engine/src/ui/providers.cpp` |
| C++ guides | [UI](../guides/index.md), [Running the game UI](../guides/running-game-ui.md) |

## Syntax

```cpp
struct image_metrics
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">colourSpace</code></td><td><code class="signature"><a href="../providers.html#symbol-image-colour-space">image_colour_space</a></code></td><td><code class="signature">image_<wbr>colour_<wbr>space::<wbr>SRGB</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">height</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">width</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
</tbody>
</table>



## Operator Overloads

### Public

#### `operator==` {#operator-3d--3d}

<div class="function-declaration" id="operator-3d--3d-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> <span class="k">operator</span>==(
    <span class="k">const</span> <a href="image-metrics.html">image_metrics</a> &amp;) <span class="k">const</span> <span class="k">noexcept</span> = <span class="k">default</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
