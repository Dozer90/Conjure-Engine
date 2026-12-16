---
kind: struct
---

[Engine](../../../engine.md) → [Ui](../../ui.md) → [store.h](../store.md)

# write_conflict
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::ui` |
| Include File Path | `engine/include/conjure/ui/store.h` |
| Source File Path | `engine/src/ui/store.cpp` |
| C++ guides | [UI](../guides/index.md), [Store and values](../guides/store-and-values.md) |

## Syntax

```cpp
struct write_conflict
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">instance</code></td><td><code class="signature"><a href="../handles/instance-handle.html">instance_handle</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">member</code></td><td><code class="signature"><a href="../handles.html#symbol-member-index">member_index</a></code></td><td><code class="signature">NO_MEMBER</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">published</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">userCause</code></td><td><code class="signature"><a href="../value/change-cause.html">change_cause</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">userTag</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">winnerCause</code></td><td><code class="signature"><a href="../value/change-cause.html">change_cause</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">winnerOrigin</code></td><td><code class="signature"><a href="../value.html#symbol-change-origin">change_origin</a></code></td><td><code class="signature">change_<wbr>origin::<wbr>DEFAULT</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">winnerTag</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
