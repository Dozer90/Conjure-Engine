---
kind: struct
---

[Engine](../../../engine.md) → [Modules](../../modules.md) → [module_manager.h](../module-manager.md)

# module_export_layout::layout_entry
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::modules` |
| Include File Path | `engine/include/conjure/modules/module_manager.h` |
| Source File Path | `engine/src/modules/module_manager.cpp` |
| C++ guides | [Loading and managing modules](../guides/loading-and-managing.md) |

## Syntax

```cpp
struct layout_entry
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">manifest</code></td><td><code class="signature"><a href="../module-manifest/module-manifest.html">module_manifest</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">root<wbr>Directory</code></td><td><code class="signature">std::filesystem::path</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
