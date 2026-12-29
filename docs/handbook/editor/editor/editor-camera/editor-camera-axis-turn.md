---
kind: struct
---

[Editor](../../../editor.md) → [User Interface](../../user-interface.md) → [editor_camera.h](../editor-camera.md)

# editor_camera::axis_turn
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::editor` |
| Include File Path | `engine/include/conjure/editor/editor_camera.h` |
| Source File Path | `engine/src/editor/core/editor_camera.cpp` |
| C++ guides | [Headless mode and the command model](../guides/headless-and-commands.md), [The editor](../guides/index.md) |

## Syntax

```cpp
struct axis_turn
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">distance</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">elapsed</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">from</code></td><td><code class="signature"><a href="../../../engine/core/math/glm-types.html#symbol-quat">math::quat</a></code></td><td><code class="signature"><a href="../../../engine/core/math/glm-types.html#symbol-quat">math::<wbr>quat</a>(<span class="mi">1.0</span>f,<wbr> <span class="mi">0.0</span>f,<wbr> <span class="mi">0.0</span>f,<wbr> <span class="mi">0.0</span>f)</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">orthographic</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">to</code></td><td><code class="signature"><a href="../../../engine/core/math/glm-types.html#symbol-mat3">math::mat3</a></code></td><td><code class="signature"><a href="../../../engine/core/math/glm-types.html#symbol-mat3">math::mat3</a>(<span class="mi">1.0</span>f)</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
