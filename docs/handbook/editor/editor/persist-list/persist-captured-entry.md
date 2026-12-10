---
kind: struct
---

[Editor](../../../editor.md) → [Applications](../../applications.md) → [persist_list.h](../persist-list.md)

# persist_captured_entry
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::editor` |
| Include File Path | `engine/include/conjure/editor/persist_list.h` |
| Source File Path | `engine/src/editor/core/persist_list.cpp` |
| API ↗ | [Headless mode and the command model](../../../../api/editor/headless-and-commands.md), [The editor](../../../../api/editor/index.md) |

## Syntax

```cpp
struct persist_captured_entry
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">covered</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="persist-entry.html">persist_<wbr>entry</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">entry</code></td><td><code class="signature"><a href="persist-entry.html">persist_entry</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">members</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="persist-member.html">persist_<wbr>member</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">order</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">removed<wbr>Descendants</code></td><td><code class="signature">std::vector&lt;<a href="../../../engine/core/uuid/uuid.html">core::uuid</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">value</code></td><td><code class="signature"><a href="persist-value.html">persist_value</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
