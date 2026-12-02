---
kind: struct
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [fields.h](../fields.md)

# kit::enum_field_props
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/fields.h` |
| Source File Path | `engine/src/editor/kit/fields.cpp` |
| API ↗ | [The editor](../../../../../api/editor/index.md), [The widget kit](../../../../../api/editor/widget-kit.md) |

## Syntax

```cpp
struct enum_field_props
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">enabled</code></td><td><code class="signature">std::span&lt;<span class="k">const</span> <span class="k">bool</span>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">height</code></td><td><code class="signature"><a href="../fields.html#symbol-kit-field-height">field_height</a></code></td><td><code class="signature">field_<wbr>height::<wbr>SMALL</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">marks</code></td><td><code class="signature"><a href="../widget.html#symbol-kit-field-mark-flags">field_mark_flags</a></code></td><td><code class="signature">field_<wbr>mark_<wbr>flags::<wbr>NONE</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">names</code></td><td><code class="signature">std::<wbr>span&lt;<wbr><span class="k">const</span> std::<wbr>string_<wbr>view&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">placeholder</code></td><td><code class="signature">std::string_view</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">width</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
