---
kind: struct
---

[Engine](../../../engine.md) → [Scripting](../../scripting.md) → [native_api.h](../native-api.md)

# conjure_ui_event_record
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::scripting` |
| Include File Path | `engine/include/conjure/scripting/native_api.h` |
| Source File Path | `engine/src/scripting/native_api.cpp` |
| C++ guides | [Hosting, the native API and hot reload](../guides/hosting-and-hot-reload.md), [Scripting](../guides/index.md) |

## Syntax

```cpp
struct conjure_ui_event_record
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">call_id</code></td><td><code class="signature">uint32_t</code></td><td>—</td><td></td></tr>
<tr><td>public</td><td><code class="signature">context</code></td><td><code class="signature">uint32_t</code></td><td>—</td><td></td></tr>
<tr><td>public</td><td><code class="signature">instance</code></td><td><code class="signature">uint64_t</code></td><td>—</td><td></td></tr>
<tr><td>public</td><td><code class="signature">member</code></td><td><code class="signature">uint32_t</code></td><td>—</td><td></td></tr>
<tr><td>public</td><td><code class="signature">method</code></td><td><code class="signature">uint8_t</code></td><td>—</td><td></td></tr>
<tr><td>public</td><td><code class="signature">payload_<wbr>offset</code></td><td><code class="signature">uint32_t</code></td><td>—</td><td></td></tr>
<tr><td>public</td><td><code class="signature">payload_size</code></td><td><code class="signature">uint32_t</code></td><td>—</td><td></td></tr>
<tr><td>public</td><td><code class="signature">player</code></td><td><code class="signature">uint8_t</code></td><td>—</td><td></td></tr>
<tr><td>public</td><td><code class="signature">reserved</code></td><td><code class="signature">uint8_t[<span class="na">9</span>]</code></td><td>—</td><td></td></tr>
<tr><td>public</td><td><code class="signature">status</code></td><td><code class="signature">uint8_t</code></td><td>—</td><td></td></tr>
<tr><td>public</td><td><code class="signature">subscription</code></td><td><code class="signature">uint32_t</code></td><td>—</td><td></td></tr>
<tr><td>public</td><td><code class="signature">subscription_<wbr>generation</code></td><td><code class="signature">uint32_t</code></td><td>—</td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
