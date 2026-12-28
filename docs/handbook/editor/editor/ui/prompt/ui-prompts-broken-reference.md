---
kind: struct
---

[Editor](../../../../editor.md) → [User Interface](../../../user-interface.md) → [prompt.h](../prompt.md)

# ui::prompts::broken_reference
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::editor::ui` |
| Include File Path | `engine/include/conjure/editor/ui/prompt.h` |
| Source File Path | `engine/src/editor/ui/prompt.cpp` |
| C++ guides | [The editor](../../guides/index.md), [The widget kit](../../guides/widget-kit.md), [The workspace UI](../../guides/workspace-ui.md) |

## Syntax

```cpp
struct broken_reference
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">anyway</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">missing</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">remove</code></td><td><code class="signature"><a href="../prompt.html#symbol-ui-prompt-action">prompt_action</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">replace</code></td><td><code class="signature"><a href="../prompt.html#symbol-ui-prompt-action">prompt_action</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">users</code></td><td><code class="signature">std::shared_ptr&lt;<a href="ui-prompt.html">prompt</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
