---
kind: struct
---

[Engine](../../../engine.md) → [Engine](../../engine.md) → [export.h](../export.md)

# export_startup_check
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::engine` |
| Include File Path | `engine/include/conjure/engine/export.h` |
| Source File Path | N/A |
| C++ guides | [Export and diagnostics](../guides/export-and-diagnostics.md), [Engine: the application and the frame](../guides/index.md) |

## Syntax

```cpp
struct export_startup_check
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">cause</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">durationMs</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f64">f64</a></code></td><td><code class="signature"><span class="mi">0.0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">exitCode</code></td><td><code class="signature">std::optional&lt;<a href="../../core/types.html#symbol-i32">i32</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">frames</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">scene</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">"pending"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">scripts</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">"pending"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">status</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">"disabled"</span></code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
