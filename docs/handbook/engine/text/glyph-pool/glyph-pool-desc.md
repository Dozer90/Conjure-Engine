---
kind: struct
---

[Engine](../../../engine.md) → [Text](../../text.md) → [glyph_pool.h](../glyph-pool.md)

# glyph_pool_desc
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::text` |
| Include File Path | `engine/include/conjure/text/glyph_pool.h` |
| Source File Path | `engine/src/text/glyph_pool.cpp` |
| C++ guides | [The glyph pool](../guides/glyph-pool.md), [Text](../guides/index.md) |

## Syntax

```cpp
struct glyph_pool_desc
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">installed<wbr>Rasteriser</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">pages</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature">DEFAULT_<wbr>GLYPH_<wbr>POOL_<wbr>PAGES</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">rasterise<wbr>Per<wbr>Frame</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature">DEFAULT_<wbr>RASTERISE_<wbr>PER_<wbr>FRAME</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">request<wbr>Capacity</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">4096</span></code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
