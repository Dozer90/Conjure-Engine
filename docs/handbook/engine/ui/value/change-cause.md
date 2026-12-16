---
kind: struct
---

[Engine](../../../engine.md) → [Ui](../../ui.md) → [value.h](../value.md)

# change_cause
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::ui` |
| Include File Path | `engine/include/conjure/ui/value.h` |
| Source File Path | `engine/src/ui/value.cpp` |
| C++ guides | [UI](../guides/index.md), [Store and values](../guides/store-and-values.md) |

## Syntax

```cpp
struct change_cause
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">flags</code></td><td><code class="signature"><a href="../value.html#symbol-change-cause-flags">change_cause_flags</a></code></td><td><code class="signature">change_<wbr>cause_<wbr>flags::<wbr>NONE</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">method</code></td><td><code class="signature"><a href="../value.html#symbol-change-method">change_method</a></code></td><td><code class="signature">change_<wbr>method::<wbr>INDIRECT</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">place<wbr>Instance</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature">INVALID_<wbr>INSTANCE_<wbr>SLOT</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">placeNode</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u16">u16</a></code></td><td><code class="signature">NO_NODE</code></td><td></td></tr>
</tbody>
</table>



## Operator Overloads

### Public

#### `operator==` {#operator-3d--3d}

<div class="function-declaration" id="operator-3d--3d-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">constexpr</span> <span class="k">bool</span> <span class="k">operator</span>==(
    <span class="k">const</span> <a href="change-cause.html">change_cause</a> &amp;) <span class="k">const</span> <span class="k">noexcept</span> = <span class="k">default</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
