---
kind: struct
---

[Engine](../../../engine.md) → [Ui](../../ui.md) → [context.h](../context.md)

# context_desc
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::ui` |
| Include File Path | `engine/include/conjure/ui/context.h` |
| Source File Path | `engine/src/ui/context.cpp` |
| C++ guides | [UI](../guides/index.md), [Store and values](../guides/store-and-values.md) |

## Syntax

```cpp
struct context_desc
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">contentScale</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">1.0</span>f</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">kind</code></td><td><code class="signature"><a href="../context.html#symbol-context-kind">context_kind</a></code></td><td><code class="signature">context_<wbr>kind::<wbr>GAME</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">owningPlayer</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u8">u8</a></code></td><td><code class="signature">PLAYER_ANY</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">reference<wbr>Size</code></td><td><code class="signature"><a href="../../core/math/glm-types.html#symbol-vec2">math::vec2</a></code></td><td><code class="signature"><a href="../../core/math/glm-types.html#symbol-vec2">math::<wbr>vec2</a>(<span class="mi">1920.0</span>f,<wbr> <span class="mi">1080.0</span>f)</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">safeArea</code></td><td><code class="signature"><a href="insets.html">insets</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">scalePolicy</code></td><td><code class="signature"><a href="../context.html#symbol-scale-policy">scale_policy</a></code></td><td><code class="signature">scale_<wbr>policy::<wbr>MATCH_<wbr>MIN</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">surface</code></td><td><code class="signature"><a href="../../core/math/rect/rect.html">math::rect</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">target</code></td><td><code class="signature"><a href="../handles/renderer-target-ref.html">renderer_target_ref</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
