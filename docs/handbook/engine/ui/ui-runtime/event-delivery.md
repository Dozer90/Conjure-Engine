---
kind: struct
---

[Engine](../../../engine.md) → [Ui](../../ui.md) → [ui_runtime.h](../ui-runtime.md)

# event_delivery
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::ui` |
| Include File Path | `engine/include/conjure/ui/ui_runtime.h` |
| Source File Path | `engine/src/ui/ui_runtime.cpp` |
| C++ guides | [UI](../guides/index.md), [Running the game UI](../guides/running-game-ui.md) |

## Syntax

```cpp
struct event_delivery
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">context</code></td><td><code class="signature"><a href="../handles.html#symbol-context-id">context_id</a></code></td><td><code class="signature">context_id::NONE</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">event</code></td><td><code class="signature"><a href="../handles.html#symbol-member-index">member_index</a></code></td><td><code class="signature">NO_MEMBER</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">instance</code></td><td><code class="signature"><a href="../handles/instance-handle.html">instance_handle</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">managed<wbr>Generation</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">managedSlot</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">method</code></td><td><code class="signature"><a href="../value.html#symbol-change-method">change_method</a></code></td><td><code class="signature">change_<wbr>method::<wbr>INDIRECT</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">payload<wbr>Offset</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">payloadSize</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">player</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u8">u8</a></code></td><td><code class="signature">PLAYER_ANY</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">released</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
