---
kind: struct
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [icons.h](../icons.md)

# kit::icon_command
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/icons.h` |
| Source File Path | `engine/src/editor/kit/icons.cpp` |
| API ↗ | [The editor](../../../../../api/editor/index.md), [The widget kit](../../../../../api/editor/widget-kit.md) |

## Syntax

```cpp
struct icon_command
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">kind</code></td><td><code class="signature"><a href="../icons.html#symbol-kit-icon-command-kind">icon_command_kind</a></code></td><td><code class="signature">icon_<wbr>command_<wbr>kind::<wbr>MOVE</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">points</code></td><td><code class="signature">std::<wbr>array&lt;<wbr>math::<wbr>vec2,<wbr> <span class="mi">3</span>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>



## Operator Overloads

### Public

#### `operator==` {#operator-3d--3d}

<div class="function-declaration" id="operator-3d--3d-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> <span class="k">operator</span>==(
    <span class="k">const</span> <a href="kit-icon-command.html">icon_command</a> &amp;) <span class="k">const</span> = <span class="k">default</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
