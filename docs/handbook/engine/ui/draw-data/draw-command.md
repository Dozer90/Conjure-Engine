---
kind: struct
---

[Engine](../../../engine.md) → [Ui](../../ui.md) → [draw_data.h](../draw-data.md)

# draw_command
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::ui` |
| Include File Path | `engine/include/conjure/ui/draw_data.h` |
| Source File Path | `engine/src/ui/draw_data.cpp` |
| C++ guides | [UI](../guides/index.md), [Store and values](../guides/store-and-values.md) |

## Syntax

```cpp
struct draw_command
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">clip</code></td><td><code class="signature"><a href="../../core/math/rect/rect.html">math::rect</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">effect</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u16">u16</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">firstIndex</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">glyphs</code></td><td><code class="signature"><a href="glyph-page-ref.html">glyph_page_ref</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">indexCount</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">material</code></td><td><code class="signature"><a href="../draw-data.html#symbol-draw-material">draw_material</a></code></td><td><code class="signature">draw_<wbr>material::<wbr>SOLID</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">texture</code></td><td><code class="signature"><a href="../../assets/asset-types.html#symbol-asset-id">assets::asset_id</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
