---
kind: struct
---

[Engine](../../../engine.md) → [Engine](../../engine.md) → [model_prefab.h](../model-prefab.md)

# model_prefab_options
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::engine` |
| Include File Path | `engine/include/conjure/engine/model_prefab.h` |
| Source File Path | N/A |
| C++ guides | [Running the engine](../guides/running-the-engine.md) |

## Syntax

```cpp
struct model_prefab_options
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">collision</code></td><td><code class="signature"><a href="../../renderer/gltf-importer.html#symbol-model-collision">renderer::<wbr>model_<wbr>collision</a></code></td><td><code class="signature">renderer::<wbr>model_<wbr>collision::<wbr>NONE</code></td><td>What to add to each authored mesh node.</td></tr>
<tr><td>public</td><td><code class="signature">collision<wbr>Meshes</code></td><td><code class="signature">std::<wbr>span&lt;<wbr><span class="k">const</span> <a href="../../assets/asset-types.html#symbol-asset-id">assets::<wbr>asset_<wbr>id</a>&gt;</code></td><td><code class="signature">{}</code></td><td>When enabled, one id per model mesh. Null skips an extra material part.</td></tr>
<tr><td>public</td><td><code class="signature">import<wbr>Cameras</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td>Include camera components on camera nodes. The nodes themselves are always kept.</td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
