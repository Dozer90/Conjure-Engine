---
kind: struct
---

[Engine](../../../engine.md) → [Scene](../../scene.md) → [prefab_nested.h](../prefab-nested.md)

# file_change
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::scene` |
| Include File Path | `engine/include/conjure/scene/prefab_nested.h` |
| Source File Path | N/A |
| C++ guides | [Scene files, prefabs and snapshots](../guides/scene-files-and-prefabs.md) |

## Syntax

```cpp
struct file_change
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">components</code></td><td><code class="signature"><a href="../../core/json/document/json-document.html">core::json::document</a></code></td><td><code class="signature">core::<wbr>json::<wbr>document::<wbr>object()</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">part</code></td><td><code class="signature"><a href="prefab-path.html">prefab_path</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">place</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr><a href="part-place.html">part_<wbr>place</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">prefab</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr><a href="../../assets/asset-types.html#symbol-asset-id">assets::<wbr>asset_<wbr>id</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">removed</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
