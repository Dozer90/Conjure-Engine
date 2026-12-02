---
kind: struct
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [controls.h](../controls.md)

# kit::segmented_props
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/controls.h` |
| Source File Path | `engine/src/editor/kit/controls.cpp` |
| API ↗ | [The editor](../../../../../api/editor/index.md), [The widget kit](../../../../../api/editor/widget-kit.md), [The workspace UI](../../../../../api/editor/workspace-ui.md) |

## Syntax

```cpp
struct segmented_props
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">emphasis</code></td><td><code class="signature"><a href="../tokens.html#symbol-kit-tone">tone</a></code></td><td><code class="signature">tone::ACCENT</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">iconSize</code></td><td><code class="signature"><a href="../tokens.html#symbol-kit-metric">metric</a></code></td><td><code class="signature">metric::<wbr>ICON_<wbr>LARGE</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">items</code></td><td><code class="signature">std::<wbr>span&lt;<wbr><span class="k">const</span> <a href="kit-segment-item.html">segment_<wbr>item</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">selected</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">size</code></td><td><code class="signature"><a href="../controls.html#symbol-kit-icon-button-size">icon_button_size</a></code></td><td><code class="signature">icon_<wbr>button_<wbr>size::<wbr>REGULAR</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
