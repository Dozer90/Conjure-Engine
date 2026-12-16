---
kind: struct
---

[Engine](../../../engine.md) → [Assets](../../assets.md) → [asset_type_registry.h](../asset-type-registry.md)

# asset_export_inspection
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::assets` |
| Include File Path | `engine/include/conjure/assets/asset_type_registry.h` |
| Source File Path | `engine/src/assets/asset_type_registry.cpp` |
| C++ guides | [Cooking, caches and packs](../guides/cooking-and-packs.md), [Database, importers and hot reload](../guides/database-and-import.md), [Assets](../guides/index.md), [Referencing and loading assets](../guides/referencing-and-loading.md) |

## Syntax

```cpp
struct asset_export_inspection
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">notices</code></td><td><code class="signature">std::vector&lt;std::string&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">refusal</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">runtime<wbr>Components</code></td><td><code class="signature">std::vector&lt;std::string&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
