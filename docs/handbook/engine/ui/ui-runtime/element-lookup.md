---
kind: struct
---

[Engine](../../../engine.md) → [Ui](../../ui.md) → [ui_runtime.h](../ui-runtime.md)

# element_lookup
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::ui` |
| Include File Path | `engine/include/conjure/ui/ui_runtime.h` |
| Source File Path | `engine/src/ui/ui_runtime.cpp` |
| C++ guides | [UI](../guides/index.md), [Running the game UI](../guides/running-game-ui.md) |

## Syntax

```cpp
struct element_lookup
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">element</code></td><td><code class="signature"><a href="../handles/element-handle.html">element_handle</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">status</code></td><td><code class="signature"><a href="../ui-runtime.html#symbol-lookup-status">lookup_status</a></code></td><td><code class="signature">lookup_<wbr>status::<wbr>NOT_<wbr>FOUND</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">type</code></td><td><code class="signature"><a href="../ui-runtime.html#symbol-element-type">element_type</a></code></td><td><code class="signature">element_<wbr>type::<wbr>PANEL</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
