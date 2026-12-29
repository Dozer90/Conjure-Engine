---
kind: struct
---

[Editor](../../../../editor.md) → [User Interface](../../../user-interface.md) → [editor_workspace.h](../editor-workspace.md)

# ui::editor_workspace::play_return
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::editor::ui` |
| Include File Path | `engine/include/conjure/editor/ui/editor_workspace.h` |
| Source File Path | `engine/src/editor/ui/editor_workspace.cpp` |
| C++ guides | [The editor](../../guides/index.md), [The workspace UI](../../guides/workspace-ui.md) |

## Syntax

```cpp
struct play_return
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">floating<wbr>Position</code></td><td><code class="signature"><a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">focus</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">fronts</code></td><td><code class="signature">std::vector&lt;<a href="ui-editor-workspace-play-front.html">play_front</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">gameNode</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">gameOrder</code></td><td><code class="signature"><span class="k">int</span></code></td><td><code class="signature">-<span class="mi">1</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">gameTab</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">previous<wbr>Order</code></td><td><code class="signature"><span class="k">int</span></code></td><td><code class="signature">-<span class="mi">1</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">root</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
