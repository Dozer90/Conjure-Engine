---
kind: struct
---

[Engine](../../../engine.md) → [Engine](../../engine.md) → [export.h](../export.md)

# export_review
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::engine` |
| Include File Path | `engine/include/conjure/engine/export.h` |
| Source File Path | N/A |
| C++ guides | [Export and diagnostics](../guides/export-and-diagnostics.md), [Engine: the application and the frame](../guides/index.md) |

## Syntax

```cpp
struct export_review
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">failure</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr><a href="export-startup-check.html">export_<wbr>startup_<wbr>check</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">keep</code></td><td><code class="signature">std::optional&lt;<span class="k">bool</span>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDestination</code></td><td><code class="signature">std::<wbr>shared_<wbr>ptr&lt;<wbr><span class="k">const</span> <a href="../export.html">destination</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">restored<wbr>Folders</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr>std::<wbr>filesystem::<wbr>path&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
