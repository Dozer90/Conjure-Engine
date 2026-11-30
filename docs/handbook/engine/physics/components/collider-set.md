---
kind: struct
---

[Engine](../../../engine.md) → [Physics](../../physics.md) → [components.h](../components.md)

# collider_set
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::physics` |
| Include File Path | `engine/include/conjure/physics/components.h` |
| Source File Path | N/A |
| API ↗ | [Bodies, colliders and characters](../../../../api/physics/bodies-and-colliders.md), [Physics](../../../../api/physics/index.md) |

## Syntax

```cpp
struct collider_set
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">box</code></td><td><code class="signature"><span class="k">const</span> <a href="box-collider.html">box_collider</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">capsule</code></td><td><code class="signature"><span class="k">const</span> <a href="capsule-collider.html">capsule_collider</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">convex</code></td><td><code class="signature"><span class="k">const</span> <a href="convex-collider.html">convex_collider</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">mesh</code></td><td><code class="signature"><span class="k">const</span> <a href="mesh-collider.html">mesh_collider</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">sphere</code></td><td><code class="signature"><span class="k">const</span> <a href="sphere-collider.html">sphere_collider</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
