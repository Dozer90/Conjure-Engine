---
kind: struct
---

[Engine](../../../engine.md) → [Text](../../text.md) → [font_document.h](../font-document.md)

# font_glyph_list
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::text` |
| Include File Path | `engine/include/conjure/text/font_document.h` |
| Source File Path | `engine/src/text/font_document.cpp` |
| C++ guides | [Fonts and import](../guides/fonts-and-import.md), [Text](../guides/index.md) |

## Syntax

```cpp
struct font_glyph_list
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">characters</code></td><td><code class="signature">std::vector&lt;char32_t&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">outlinesPx</code></td><td><code class="signature">std::vector&lt;<a href="../../core/types.html#symbol-f64">f64</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">sizesPx</code></td><td><code class="signature">std::vector&lt;<a href="../../core/types.html#symbol-f64">f64</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>



## Operator Overloads

### Public

#### `operator==` {#operator-3d--3d}

<div class="function-declaration" id="operator-3d--3d-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> <span class="k">operator</span>==(
    <span class="k">const</span> <a href="font-glyph-list.html">font_glyph_list</a> &amp;) <span class="k">const</span> = <span class="k">default</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
