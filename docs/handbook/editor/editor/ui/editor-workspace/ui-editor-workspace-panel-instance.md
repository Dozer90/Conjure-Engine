---
kind: struct
---

[Editor](../../../../editor.md) → [User Interface](../../../user-interface.md) → [editor_workspace.h](../editor-workspace.md)

# ui::editor_workspace::panel_instance
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::editor::ui` |
| Include File Path | `engine/include/conjure/editor/ui/editor_workspace.h` |
| Source File Path | `engine/src/editor/ui/editor_workspace.cpp` |
| API ↗ | [The editor](../../../../../api/editor/index.md), [The workspace UI](../../../../../api/editor/workspace-ui.md) |

## Syntax

```cpp
struct panel_instance
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">lastOpen</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">name</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">panel</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../editor-panel/ui-editor-panel.html">editor_<wbr>panel</a>&gt;</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-legacy-anchors:start -->
<a id="constructors"></a>
<a id="destructors"></a>
<a id="functions"></a>
<!-- doc-legacy-anchors:end -->
