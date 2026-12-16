---
kind: struct
---

[Engine](../../../engine.md) → [Text](../../text.md) → [glyph_pool.h](../glyph-pool.md)

# glyph_lookup
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::text` |
| Include File Path | `engine/include/conjure/text/glyph_pool.h` |
| Source File Path | `engine/src/text/glyph_pool.cpp` |
| C++ guides | [The glyph pool](../guides/glyph-pool.md), [Text](../guides/index.md) |

## Syntax

```cpp
struct glyph_lookup
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">placement</code></td><td><code class="signature"><a href="glyph-placement.html">glyph_placement</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">request</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature">NO_GLYPH_REQUEST</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">scale</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">1.0</span>f</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">status</code></td><td><code class="signature"><a href="../glyph-pool.html#symbol-glyph-lookup-status">glyph_lookup_status</a></code></td><td><code class="signature">glyph_<wbr>lookup_<wbr>status::<wbr>REQUESTED</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
