---
kind: struct
---

[Engine](../../../engine.md) → [Scripting](../../scripting.md) → [script_runtime.h](../script-runtime.md)

# ui_event_batch
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::scripting` |
| Include File Path | `engine/include/conjure/scripting/script_runtime.h` |
| Source File Path | `engine/src/scripting/script_runtime.cpp` |
| C++ guides | [Scripting](../guides/index.md), [Scripts, components and the runtime](../guides/scripts-and-components.md) |

## Syntax

```cpp
struct ui_event_batch
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">payload</code></td><td><code class="signature">std::span&lt;<span class="k">const</span> <a href="../../core/types.html#symbol-u8">u8</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">records</code></td><td><code class="signature">std::<wbr>span&lt;<wbr><a href="../native-api/conjure-ui-event-record.html">conjure_<wbr>ui_<wbr>event_<wbr>record</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
