---
kind: struct
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [icons.h](../icons.md)

# kit::icon_element
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/icons.h` |
| Source File Path | `engine/src/editor/kit/icons.cpp` |
| API ↗ | [The editor](../../../../../api/editor/index.md), [The widget kit](../../../../../api/editor/widget-kit.md) |

## Syntax

```cpp
struct icon_element
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">cap</code></td><td><code class="signature"><a href="../icons.html#symbol-kit-icon-line-cap">icon_line_cap</a></code></td><td><code class="signature">icon_<wbr>line_<wbr>cap::<wbr>BUTT</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">dashes</code></td><td><code class="signature">std::vector&lt;<a href="../../../../engine/core/types.html#symbol-f32">f32</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">fill</code></td><td><code class="signature"><a href="kit-icon-paint.html">icon_paint</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">fillOpacity</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">1.0</span>f</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">fillRule</code></td><td><code class="signature"><a href="../icons.html#symbol-kit-icon-fill-rule">icon_fill_rule</a></code></td><td><code class="signature">icon_<wbr>fill_<wbr>rule::<wbr>NONZERO</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">join</code></td><td><code class="signature"><a href="../icons.html#symbol-kit-icon-line-join">icon_line_join</a></code></td><td><code class="signature">icon_<wbr>line_<wbr>join::<wbr>MITER</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">path</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="kit-icon-command.html">icon_<wbr>command</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">stroke</code></td><td><code class="signature"><a href="kit-icon-paint.html">icon_paint</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">stroke<wbr>Opacity</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">1.0</span>f</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">strokeWidth</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">1.0</span>f</code></td><td></td></tr>
</tbody>
</table>



## Operator Overloads

### Public

#### `operator==` {#operator-3d--3d}

<div class="function-declaration" id="operator-3d--3d-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> <span class="k">operator</span>==(
    <span class="k">const</span> <a href="kit-icon-element.html">icon_element</a> &amp;) <span class="k">const</span> = <span class="k">default</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
