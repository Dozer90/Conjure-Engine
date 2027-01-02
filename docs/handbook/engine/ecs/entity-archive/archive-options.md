---
kind: struct
---

[Engine](../../../engine.md) → [ECS](../../ecs.md) → [entity_archive.h](../entity-archive.md)

# archive_options
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::ecs` |
| Include File Path | `engine/include/conjure/ecs/entity_archive.h` |
| Source File Path | `engine/src/ecs/entity_archive.cpp` |
| C++ guides | [Archives and serialisation](../guides/archives-and-serialization.md) |

## Syntax

```cpp
struct archive_options
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">keep<wbr>External<wbr>References</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">keep<wbr>Serializer<wbr>References</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">only</code></td><td><code class="signature"><span class="k">const</span> <a href="../component/component-mask.html">component_mask</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-legacy-anchors:start -->
<a id="constructors"></a>
<a id="destructors"></a>
<a id="functions"></a>
<!-- doc-legacy-anchors:end -->
