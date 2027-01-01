---
kind: struct
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [views.h](../views.md)

# kit::tree_view_events
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/views.h` |
| Source File Path | `engine/src/editor/kit/views.cpp` |
| C++ guides | [The editor](../../guides/index.md), [The widget kit](../../guides/widget-kit.md) |

## Syntax

```cpp
struct tree_view_events
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">activate</code></td><td><code class="signature">std::optional&lt;<a href="../../../../engine/core/types.html#symbol-usize">usize</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">context</code></td><td><code class="signature">std::optional&lt;<a href="../../../../engine/core/types.html#symbol-usize">usize</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">contextAt</code></td><td><code class="signature"><a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a></code></td><td><code class="signature"><a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::<wbr>vec2</a>(<span class="mi">0.0</span>f,<wbr> <span class="mi">0.0</span>f)</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">drop</code></td><td><code class="signature">std::optional&lt;<a href="kit-tree-drop.html">tree_drop</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">open</code></td><td><code class="signature">std::optional&lt;<a href="../../../../engine/core/types.html#symbol-usize">usize</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">rename</code></td><td><code class="signature"><a href="../widget/kit-edit-result.html">edit_result</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">select</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr><a href="kit-tree-select.html">tree_<wbr>select</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">toggle</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr><a href="kit-tree-toggle.html">tree_<wbr>toggle</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
