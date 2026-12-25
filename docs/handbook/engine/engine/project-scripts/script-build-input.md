---
kind: struct
---

[Engine](../../../engine.md) → [Engine](../../engine.md) → [project_scripts.h](../project-scripts.md)

# script_build_input
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::engine` |
| Include File Path | `engine/include/conjure/engine/project_scripts.h` |
| Source File Path | `engine/src/engine/project_scripts.cpp` |
| C++ guides | N/A |

## Syntax

```cpp
struct script_build_input
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">hash</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">path</code></td><td><code class="signature">std::filesystem::path</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">state</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr><a href="../../core/vfs/native-file-system/vfs-native-file-identity.html">core::<wbr>vfs::<wbr>native_<wbr>file_<wbr>identity</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-legacy-anchors:start -->
<a id="operator-3d--3d"></a>
<a id="operator-3d--3d-1"></a>
<a id="operator-overloads"></a>
<a id="public"></a>
<!-- doc-legacy-anchors:end -->
