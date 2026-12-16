---
kind: struct
---

[Engine](../../../engine.md) → [Ui](../../ui.md) → [draw_data.h](../draw-data.md)

# draw_data
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::ui` |
| Include File Path | `engine/include/conjure/ui/draw_data.h` |
| Source File Path | `engine/src/ui/draw_data.cpp` |
| C++ guides | [UI](../guides/index.md), [Store and values](../guides/store-and-values.md) |

## Syntax

```cpp
struct CONJURE_API draw_data
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">commands</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="draw-command.html">draw_<wbr>command</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">effects</code></td><td><code class="signature">std::vector&lt;<a href="text-effect.html">text_effect</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">indices</code></td><td><code class="signature">std::vector&lt;<a href="../../core/types.html#symbol-u32">u32</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">target</code></td><td><code class="signature"><a href="../handles/renderer-target-ref.html">renderer_target_ref</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">vertices</code></td><td><code class="signature">std::vector&lt;<a href="draw-vertex.html">draw_vertex</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">viewport</code></td><td><code class="signature"><a href="../../core/math/rect/urect.html">math::urect</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `clear` {#function-clear}

<div class="function-declaration" id="function-clear-1"><pre><code><span class="k">void</span> clear() <span class="k">noexcept</span>;</code></pre></div>

<p>Empties the arrays, keeping their capacity, and resets the viewport and target.</p>

#### `empty` {#function-empty}

<div class="function-declaration" id="function-empty-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> empty() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when nothing is drawn.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
