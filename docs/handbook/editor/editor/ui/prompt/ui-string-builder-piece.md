---
kind: struct
---

[Editor](../../../../editor.md) → [User Interface](../../../user-interface.md) → [prompt.h](../prompt.md)

# ui::string_builder::piece
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::editor::ui` |
| Include File Path | `engine/include/conjure/editor/ui/prompt.h` |
| Source File Path | `engine/src/editor/ui/prompt.cpp` |
| C++ guides | [The editor](../../guides/index.md), [The widget kit](../../guides/widget-kit.md), [The workspace UI](../../guides/workspace-ui.md) |

## Syntax

```cpp
struct piece
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">colour</code></td><td><code class="signature"><a href="../../kit/tokens.html#symbol-kit-colour-token">kit::colour_token</a></code></td><td><code class="signature">kit::<wbr>colour_<wbr>token::<wbr>BODY_<wbr>TEXT</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">icon</code></td><td><code class="signature"><a href="ui-prompt-icon.html">prompt_icon</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">path</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">reference</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">strong</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">text</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
