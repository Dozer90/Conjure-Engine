---
kind: struct
---

[Engine](../../../engine.md) → [Text](../../text.md) → [text_layout.h](../text-layout.md)

# text_metrics
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::text` |
| Include File Path | `engine/include/conjure/text/text_layout.h` |
| Source File Path | N/A |
| C++ guides | [Fonts and import](../guides/fonts-and-import.md), [Text](../guides/index.md), [Laying out text](../guides/laying-out-text.md) |

## Syntax

```cpp
struct text_metrics
```

## Derived Classes


<details><summary>Classes that use this as a base</summary>

<ul>

<li><a href="../../../editor/editor/kit/paint/kit-fixed-text-metrics.html">kit::fixed_text_metrics</a></li>

</ul>

</details>





## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">appliedScale</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">1.0</span>f</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">baseline</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">lineCount</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u16">u16</a></code></td><td><code class="signature"><span class="mi">1</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">size</code></td><td><code class="signature"><a href="../../core/math/glm-types.html#symbol-vec2">math::vec2</a></code></td><td><code class="signature"><a href="../../core/math/glm-types.html#symbol-vec2">math::vec2</a>(<span class="mi">0.0</span>f)</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">truncated</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
