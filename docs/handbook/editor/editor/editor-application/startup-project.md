---
kind: struct
---

[Editor](../../../editor.md) → [Applications](../../applications.md) → [editor_application.h](../editor-application.md)

# startup_project
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::editor` |
| Include File Path | `engine/include/conjure/editor/editor_application.h` |
| Source File Path | `engine/src/editor/core/editor_application.cpp` |
| C++ guides | [The AI control protocol](../guides/ai-protocol.md), [Headless mode and the command model](../guides/headless-and-commands.md), [The editor](../guides/index.md) |

## Syntax

```cpp
struct startup_project
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">mode</code></td><td><code class="signature"><a href="../project-trust.html#symbol-project-open-mode">project_open_mode</a></code></td><td><code class="signature">project_<wbr>open_<wbr>mode::<wbr>TRUSTED</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">open</code></td><td><code class="signature">std::filesystem::path</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">unanswered</code></td><td><code class="signature">std::filesystem::path</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-legacy-anchors:start -->
<a id="constructors"></a>
<a id="destructors"></a>
<a id="functions"></a>
<!-- doc-legacy-anchors:end -->
