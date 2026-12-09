---
kind: struct
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [controls.h](../controls.md)

# kit::button_props
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/controls.h` |
| Source File Path | `engine/src/editor/kit/controls.cpp` |
| API ↗ | [The editor](../../../../../api/editor/index.md), [The widget kit](../../../../../api/editor/widget-kit.md), [The workspace UI](../../../../../api/editor/workspace-ui.md) |

## Syntax

```cpp
struct button_props
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">compact</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">corners</code></td><td><code class="signature"><a href="../paint.html#symbol-kit-corner-flags">corner_flags</a></code></td><td><code class="signature">corner_<wbr>flags::<wbr>ALL</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">detail</code></td><td><code class="signature">std::string_view</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">dropdown</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">emphasis</code></td><td><code class="signature"><a href="../tokens.html#symbol-kit-tone">tone</a></code></td><td><code class="signature">tone::NONE</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">fill</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">height</code></td><td><code class="signature"><a href="../controls.html#symbol-kit-control-height">control_height</a></code></td><td><code class="signature">control_<wbr>height::<wbr>REGULAR</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">icon</code></td><td><code class="signature">std::string_view</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">iconSize</code></td><td><code class="signature"><a href="../tokens.html#symbol-kit-metric">metric</a></code></td><td><code class="signature">metric::ICON</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">label</code></td><td><code class="signature">std::string_view</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">look</code></td><td><code class="signature"><a href="../controls.html#symbol-kit-button-look">button_look</a></code></td><td><code class="signature">button_<wbr>look::<wbr>FRAMED</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">monoDetail</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">name</code></td><td><code class="signature">std::string_view</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">open</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">shortcut</code></td><td><code class="signature">std::string_view</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
