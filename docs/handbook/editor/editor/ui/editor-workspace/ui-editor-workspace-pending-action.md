---
kind: struct
---

[Editor](../../../../editor.md) → [User Interface](../../../user-interface.md) → [editor_workspace.h](../editor-workspace.md)

# ui::editor_workspace::pending_action
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::editor::ui` |
| Include File Path | `engine/include/conjure/editor/ui/editor_workspace.h` |
| Source File Path | `engine/src/editor/ui/editor_workspace.cpp` |
| C++ guides | [The editor](../../guides/index.md), [The workspace UI](../../guides/workspace-ui.md) |

## Syntax

```cpp
struct CONJURE_API pending_action
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">explicit</span> pending_action(
    <a href="../editor-workspace.html#symbol-ui-editor-workspace-pending-kind">pending_kind</a> trigger);</code></td><td></td></tr>
</tbody>
</table>



## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">imports</code></td><td><code class="signature"><a href="../editor-workspace.html#symbol-ui-editor-workspace-import-step">import_step</a></code></td><td><code class="signature">import_step::ASK</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">kind</code></td><td><code class="signature"><a href="../editor-workspace.html#symbol-ui-editor-workspace-pending-kind">pending_kind</a></code></td><td>—</td><td></td></tr>
<tr><td>public</td><td><code class="signature">may<wbr>Stop<wbr>Export</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">mode</code></td><td><code class="signature"><a href="../../project-trust.html#symbol-project-open-mode">project_open_mode</a></code></td><td><code class="signature">project_<wbr>open_<wbr>mode::<wbr>TRUSTED</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">name</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">path</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">project<wbr>Template</code></td><td><code class="signature"><a href="../editor-workspace.html#symbol-ui-project-flow-project-template">project_<wbr>flow::<wbr>project_<wbr>template</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">rename</code></td><td><code class="signature">std::<wbr>shared_<wbr>ptr&lt;<wbr><span class="k">const</span> <a href="../../editor-context.html">project_<wbr>rename</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">sceneSettled</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">starterItems</code></td><td><code class="signature">std::vector&lt;std::string&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">trustsFirst</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
