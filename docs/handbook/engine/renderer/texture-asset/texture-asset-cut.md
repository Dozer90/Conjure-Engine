---
kind: struct
---

[Engine](../../../engine.md) → [Renderer](../../renderer.md) → [texture_asset.h](../texture-asset.md)

# texture_asset::cut
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::renderer` |
| Include File Path | `engine/include/conjure/renderer/texture_asset.h` |
| Source File Path | `engine/src/renderer/assets/texture_asset.cpp` |
| C++ guides | [Rendering](../guides/index.md), [JPEG XL images](../guides/jpeg-xl.md), [Renderer assets](../guides/renderer-assets.md) |

## Syntax

```cpp
struct cut
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">clips</code></td><td><code class="signature">std::vector&lt;<a href="texture-asset-sheet-name.html">sheet_name</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">frames</code></td><td><code class="signature">std::vector&lt;<a href="texture-asset-sheet-name.html">sheet_name</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">grid</code></td><td><code class="signature"><a href="../sprite-sheet/sprite-grid.html">sprite_grid</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">sheet</code></td><td><code class="signature"><a href="../sprite-sheet/sprite-sheet.html">sprite_sheet</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
