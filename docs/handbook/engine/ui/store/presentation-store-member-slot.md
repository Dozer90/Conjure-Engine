---
kind: struct
---

[Engine](../../../engine.md) → [Ui](../../ui.md) → [store.h](../store.md)

# presentation_store::member_slot
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::ui` |
| Include File Path | `engine/include/conjure/ui/store.h` |
| Source File Path | `engine/src/ui/store.cpp` |
| C++ guides | [UI](../guides/index.md), [Store and values](../guides/store-and-values.md) |

## Syntax

```cpp
struct member_slot
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">conflict<wbr>Cause</code></td><td><code class="signature"><a href="../value/change-cause.html">change_cause</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">conflict<wbr>Writer<wbr>Tag</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">direction</code></td><td><code class="signature"><a href="../value.html#symbol-member-direction">member_direction</a></code></td><td><code class="signature">member_<wbr>direction::<wbr>SHARED</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">flags</code></td><td><code class="signature"><a href="../store.html#symbol-member-flags">member_flags</a></code></td><td><code class="signature">member_<wbr>flags::<wbr>NONE</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">kind</code></td><td><code class="signature"><a href="../value.html#symbol-value-kind">value_kind</a></code></td><td><code class="signature">value_kind::BOOL</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">lastCause</code></td><td><code class="signature"><a href="../value/change-cause.html">change_cause</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">last<wbr>Change<wbr>Frame</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">lastOrigin</code></td><td><code class="signature"><a href="../value.html#symbol-change-origin">change_origin</a></code></td><td><code class="signature">change_<wbr>origin::<wbr>DEFAULT</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">pending</code></td><td><code class="signature"><a href="../value.html#symbol-inline-value">inline_value</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">pendingCause</code></td><td><code class="signature"><a href="../value/change-cause.html">change_cause</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">pending<wbr>Origin</code></td><td><code class="signature"><a href="../value.html#symbol-change-origin">change_origin</a></code></td><td><code class="signature">change_<wbr>origin::<wbr>DEFAULT</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">pending<wbr>Writer<wbr>Tag</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">previous</code></td><td><code class="signature"><a href="../value.html#symbol-inline-value">inline_value</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">published</code></td><td><code class="signature"><a href="../value.html#symbol-inline-value">inline_value</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">type</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">writerTag</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
