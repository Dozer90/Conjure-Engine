---
kind: struct
---

[Engine](../../../engine.md) → [Engine](../../engine.md) → [application.h](../application.md)

# application::refused_subsystem
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::engine` |
| Include File Path | `engine/include/conjure/engine/application.h` |
| Source File Path | `engine/src/engine/application.cpp` |
| C++ guides | [The frame, layers and time](../guides/frame-layers-and-time.md), [Engine: the application and the frame](../guides/index.md), [Running the engine](../guides/running-the-engine.md) |

## Syntax

```cpp
struct refused_subsystem
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">module</code></td><td><code class="signature"><a href="../../modules/module-types/module-id.html">modules::module_id</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">subsystem</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../engine-subsystem/engine-subsystem.html">engine_<wbr>subsystem</a>&gt;</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
