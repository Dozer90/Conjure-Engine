---
kind: struct
---

[Engine](../../../engine.md) → [ECS](../../ecs.md) → [entity_archive.h](../entity-archive.md)

# archive_component
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::ecs` |
| Include File Path | `engine/include/conjure/ecs/entity_archive.h` |
| Source File Path | `engine/src/ecs/entity_archive.cpp` |
| C++ guides | [Archives and serialisation](../guides/archives-and-serialization.md) |

## Syntax

```cpp
struct archive_component
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">bytes</code></td><td><code class="signature"><a href="component-payload.html">component_payload</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">id</code></td><td><code class="signature"><a href="../component/component-id.html">component_id</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">layout</code></td><td><code class="signature"><span class="k">const</span> <a href="../../core/reflect/type-info/reflect-type-info.html">core::<wbr>reflect::<wbr>type_<wbr>info</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-legacy-anchors:start -->
<a id="constructors"></a>
<a id="destructors"></a>
<a id="functions"></a>
<!-- doc-legacy-anchors:end -->
