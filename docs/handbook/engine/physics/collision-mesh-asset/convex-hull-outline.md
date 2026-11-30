---
kind: struct
---

[Engine](../../../engine.md) → [Physics](../../physics.md) → [collision_mesh_asset.h](../collision-mesh-asset.md)

# convex_hull_outline
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::physics` |
| Include File Path | `engine/include/conjure/physics/collision_mesh_asset.h` |
| Source File Path | `engine/src/physics/collision_mesh_asset.cpp` |
| API ↗ | [Bodies, colliders and characters](../../../../api/physics/bodies-and-colliders.md), [Physics](../../../../api/physics/index.md) |

## Syntax

```cpp
struct convex_hull_outline
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">corners</code></td><td><code class="signature">std::vector&lt;<a href="../../core/math/glm-types.html#symbol-vec3">math::vec3</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">edges</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr>std::<wbr>array&lt;<wbr>u32,<wbr> <span class="mi">2</span>&gt;&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
