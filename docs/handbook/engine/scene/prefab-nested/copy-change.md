---
kind: struct
---

[Engine](../../../engine.md) → [Scene](../../scene.md) → [prefab_nested.h](../prefab-nested.md)

# copy_change
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::scene` |
| Include File Path | `engine/include/conjure/scene/prefab_nested.h` |
| Source File Path | N/A |
| C++ guides | [Scene files, prefabs and snapshots](../guides/scene-files-and-prefabs.md) |

## Syntax

```cpp
struct copy_change
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">action</code></td><td><code class="signature"><a href="../prefab-nested.html#symbol-copy-change-operation">operation</a></code></td><td><code class="signature">operation::<wbr>COMPONENT</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">below</code></td><td><code class="signature">std::vector&lt;<a href="prefab-path.html">prefab_path</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">component</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">entry</code></td><td><code class="signature">std::optional&lt;<a href="../../core/types.html#symbol-usize">usize</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">field</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">part</code></td><td><code class="signature"><a href="prefab-path.html">prefab_path</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
