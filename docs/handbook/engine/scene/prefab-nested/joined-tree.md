---
kind: struct
---

[Engine](../../../engine.md) → [Scene](../../scene.md) → [prefab_nested.h](../prefab-nested.md)

# joined_tree
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::scene` |
| Include File Path | `engine/include/conjure/scene/prefab_nested.h` |
| Source File Path | N/A |
| C++ guides | [Scene files, prefabs and snapshots](../guides/scene-files-and-prefabs.md) |

## Syntax

```cpp
struct joined_tree
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">archive</code></td><td><code class="signature">std::<wbr>shared_<wbr>ptr&lt;<wbr><span class="k">const</span> <a href="../../ecs/entity-archive/entity-archive.html">ecs::<wbr>entity_<wbr>archive</a>&gt;</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">madeFrom</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">oldIds</code></td><td><code class="signature">std::vector&lt;<a href="old-name.html">old_name</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">table</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="joined-entry.html">joined_<wbr>entry</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">waiting</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="waiting-part.html">waiting_<wbr>part</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
