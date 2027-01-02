---
kind: struct
---

[Engine](../../../engine.md) → [ECS](../../ecs.md) → [entity_labels.h](../entity-labels.md)

# entity_labels
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::ecs` |
| Include File Path | `engine/include/conjure/ecs/entity_labels.h` |
| Source File Path | `engine/src/ecs/entity_labels.cpp` |
| C++ guides | N/A |

## Syntax

```cpp
struct entity_labels
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">live</code></td><td><code class="signature"><a href="../../core/log/log-label.html">core::<wbr>log_<wbr>label</a> (*)(<span class="k">const</span> <a href="../world/world.html">world</a> &amp;world,<wbr> <a href="../entity/entity.html">entity</a> target)</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">stored</code></td><td><code class="signature"><a href="../../core/log/log-label.html">core::<wbr>log_<wbr>label</a> (*)(<a href="../../core/types.html#symbol-usize">usize</a> index,<wbr> <span class="k">const</span> <a href="../../core/json/value/json-value.html">core::<wbr>json::<wbr>value</a> &amp;components)</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
