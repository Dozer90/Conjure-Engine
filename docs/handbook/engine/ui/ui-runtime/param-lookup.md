---
kind: struct
---

[Engine](../../../engine.md) → [Ui](../../ui.md) → [ui_runtime.h](../ui-runtime.md)

# param_lookup
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::ui` |
| Include File Path | `engine/include/conjure/ui/ui_runtime.h` |
| Source File Path | `engine/src/ui/ui_runtime.cpp` |
| C++ guides | [UI](../guides/index.md), [Running the game UI](../guides/running-game-ui.md) |

## Syntax

```cpp
struct param_lookup
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">direction</code></td><td><code class="signature"><a href="../value.html#symbol-member-direction">member_direction</a></code></td><td><code class="signature">member_<wbr>direction::<wbr>SHARED</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">kind</code></td><td><code class="signature"><a href="../value.html#symbol-value-kind">value_kind</a></code></td><td><code class="signature">value_kind::BOOL</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">member</code></td><td><code class="signature"><a href="../handles.html#symbol-member-index">member_index</a></code></td><td><code class="signature">NO_MEMBER</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">status</code></td><td><code class="signature"><a href="../ui-runtime.html#symbol-lookup-status">lookup_status</a></code></td><td><code class="signature">lookup_<wbr>status::<wbr>NOT_<wbr>FOUND</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">typeHash</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
