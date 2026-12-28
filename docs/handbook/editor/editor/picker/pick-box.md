---
kind: struct
---

[Editor](../../../editor.md) → [User Interface](../../user-interface.md) → [picker.h](../picker.md)

# pick_box
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::editor` |
| Include File Path | `engine/include/conjure/editor/picker.h` |
| Source File Path | `engine/src/editor/core/picker.cpp` |
| C++ guides | [Headless mode and the command model](../guides/headless-and-commands.md), [The editor](../guides/index.md) |

## Syntax

```cpp
struct pick_box
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">drawn</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">local</code></td><td><code class="signature"><a href="../../../engine/core/math/aabb/aabb.html">math::aabb</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">origin</code></td><td><code class="signature"><a href="../../../engine/core/math/glm-types.html#symbol-vec3">math::vec3</a></code></td><td><code class="signature"><a href="../../../engine/core/math/glm-types.html#symbol-vec3">math::vec3</a>(<span class="mi">0.0</span>f)</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">sprite</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">world<wbr>From<wbr>Local</code></td><td><code class="signature"><a href="../../../engine/core/math/glm-types.html#symbol-mat4">math::mat4</a></code></td><td><code class="signature"><a href="../../../engine/core/math/glm-types.html#symbol-mat4">math::mat4</a>(<span class="mi">1.0</span>f)</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
