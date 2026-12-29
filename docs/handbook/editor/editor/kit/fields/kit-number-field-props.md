---
kind: struct
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [fields.h](../fields.md)

# kit::number_field_props
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/fields.h` |
| Source File Path | `engine/src/editor/kit/fields.cpp` |
| C++ guides | [The editor](../../guides/index.md), [The widget kit](../../guides/widget-kit.md) |

## Syntax

```cpp
struct number_field_props
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">corners</code></td><td><code class="signature"><a href="../paint.html#symbol-kit-corner-flags">corner_flags</a></code></td><td><code class="signature">corner_<wbr>flags::<wbr>ALL</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">decimals</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-i32">i32</a></code></td><td><code class="signature">-<span class="mi">1</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">dragDecimals</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-i32">i32</a></code></td><td><code class="signature">-<span class="mi">1</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">height</code></td><td><code class="signature"><a href="../fields.html#symbol-kit-field-height">field_height</a></code></td><td><code class="signature">field_<wbr>height::<wbr>SMALL</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">joinedLeft</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">marks</code></td><td><code class="signature"><a href="../widget.html#symbol-kit-field-mark-flags">field_mark_flags</a></code></td><td><code class="signature">field_<wbr>mark_<wbr>flags::<wbr>NONE</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">maximum</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f64">f64</a></code></td><td><code class="signature">std::<wbr>numeric_<wbr>limits&lt;<wbr><a href="../../../../engine/core/types.html#symbol-f64">f64</a>&gt;::<wbr>infinity()</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">minimum</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f64">f64</a></code></td><td><code class="signature">-std::<wbr>numeric_<wbr>limits&lt;<wbr><a href="../../../../engine/core/types.html#symbol-f64">f64</a>&gt;::<wbr>infinity()</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">rounded</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">speed</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f64">f64</a></code></td><td><code class="signature"><span class="mi">0.01</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">takeFocus</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">track</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">unit</code></td><td><code class="signature">std::string_view</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">width</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
