---
kind: struct
---

[Engine](../../../engine.md) → [Ui](../../ui.md) → [store.h](../store.md)

# member_layout
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::ui` |
| Include File Path | `engine/include/conjure/ui/store.h` |
| Source File Path | `engine/src/ui/store.cpp` |
| C++ guides | [UI](../guides/index.md), [Store and values](../guides/store-and-values.md) |

## Syntax

```cpp
struct member_layout
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">capacity</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature">DEFAULT_<wbr>STRING_<wbr>CAPACITY</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">defaultValue</code></td><td><code class="signature"><a href="../value/value-view.html">value_view</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">direction</code></td><td><code class="signature"><a href="../value.html#symbol-member-direction">member_direction</a></code></td><td><code class="signature">member_<wbr>direction::<wbr>SHARED</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">enumValues</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">record</code></td><td><code class="signature">std::<wbr>shared_<wbr>ptr&lt;<wbr><span class="k">const</span> <a href="../value-data/record-type.html">record_<wbr>type</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
