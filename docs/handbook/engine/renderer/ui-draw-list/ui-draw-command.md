---
kind: struct
---

[Engine](../../../engine.md) → [Renderer](../../renderer.md) → [ui_draw_list.h](../ui-draw-list.md)

# ui_draw_command
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::renderer` |
| Include File Path | `engine/include/conjure/renderer/ui_draw_list.h` |
| Source File Path | `engine/src/renderer/ui_draw_list.cpp` |
| C++ guides | [Rendering](../guides/index.md), [Rendering a frame](../guides/rendering-a-frame.md) |

## Syntax

```cpp
struct ui_draw_command
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">clip</code></td><td><code class="signature"><a href="../../core/math/rect/rect.html">math::rect</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">edgeGain</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">firstIndex</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">indexCount</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">material</code></td><td><code class="signature"><a href="../ui-draw-list.html#symbol-ui-material">ui_material</a></code></td><td><code class="signature">ui_<wbr>material::<wbr>SOLID</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">nearest</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">texture</code></td><td><code class="signature"><a href="../gpu-ids.html#symbol-gpu-texture-id">gpu_texture_id</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
