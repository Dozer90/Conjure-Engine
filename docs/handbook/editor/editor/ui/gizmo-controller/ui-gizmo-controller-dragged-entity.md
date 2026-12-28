---
kind: struct
---

[Editor](../../../../editor.md) → [User Interface](../../../user-interface.md) → [gizmo_controller.h](../gizmo-controller.md)

# ui::gizmo_controller::dragged_entity
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::editor::ui` |
| Include File Path | `engine/include/conjure/editor/ui/gizmo_controller.h` |
| Source File Path | `engine/src/editor/ui/gizmo_controller.cpp` |
| C++ guides | [The editor](../../guides/index.md), [The workspace UI](../../guides/workspace-ui.md) |

## Syntax

```cpp
struct dragged_entity
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">guid</code></td><td><code class="signature"><a href="../../../../engine/core/uuid/uuid.html">core::uuid</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">initialScale</code></td><td><code class="signature"><a href="../../../../engine/core/math/glm-types.html#symbol-vec3">math::vec3</a></code></td><td><code class="signature"><a href="../../../../engine/core/math/glm-types.html#symbol-vec3">math::vec3</a>(<span class="mi">1.0</span>f)</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">sentPosition</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">sentRotation</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">sentScale</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">stretch</code></td><td><code class="signature"><a href="../../../../engine/core/math/glm-types.html#symbol-vec3">math::vec3</a></code></td><td><code class="signature"><a href="../../../../engine/core/math/glm-types.html#symbol-vec3">math::vec3</a>(<span class="mi">1.0</span>f)</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">worldMatrix</code></td><td><code class="signature"><a href="../../../../engine/core/math/glm-types.html#symbol-mat4">math::mat4</a></code></td><td><code class="signature"><a href="../../../../engine/core/math/glm-types.html#symbol-mat4">math::mat4</a>(<span class="mi">1.0</span>f)</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-legacy-anchors:start -->
<a id="constructors"></a>
<a id="destructors"></a>
<a id="functions"></a>
<!-- doc-legacy-anchors:end -->
