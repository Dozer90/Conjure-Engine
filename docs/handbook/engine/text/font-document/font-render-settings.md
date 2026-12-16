---
kind: struct
---

[Engine](../../../engine.md) → [Text](../../text.md) → [font_document.h](../font-document.md)

# font_render_settings
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::text` |
| Include File Path | `engine/include/conjure/text/font_document.h` |
| Source File Path | `engine/src/text/font_document.cpp` |
| C++ guides | [Fonts and import](../guides/fonts-and-import.md), [Text](../guides/index.md) |

## Syntax

```cpp
struct font_render_settings
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">dynamic</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr><a href="font-dynamic-settings.html">font_<wbr>dynamic_<wbr>settings</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">hinting</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr><a href="../font-document.html#symbol-font-hinting">font_<wbr>hinting</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">mode</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr><a href="../font-document.html#symbol-font-render-mode">font_<wbr>render_<wbr>mode</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">raster</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr><a href="font-raster-settings.html">font_<wbr>raster_<wbr>settings</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">sdf</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr><a href="font-sdf-settings.html">font_<wbr>sdf_<wbr>settings</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">subpixel<wbr>Below<wbr>Px</code></td><td><code class="signature">std::optional&lt;<a href="../../core/types.html#symbol-u32">u32</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>



## Operator Overloads

### Public

#### `operator==` {#operator-3d--3d}

<div class="function-declaration" id="operator-3d--3d-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> <span class="k">operator</span>==(
    <span class="k">const</span> <a href="font-render-settings.html">font_render_settings</a> &amp;) <span class="k">const</span> = <span class="k">default</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
