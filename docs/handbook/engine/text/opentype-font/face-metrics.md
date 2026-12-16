---
kind: struct
---

[Engine](../../../engine.md) → [Text](../../text.md) → [opentype_font.h](../opentype-font.md)

# face_metrics
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::text` |
| Include File Path | `engine/include/conjure/text/opentype_font.h` |
| Source File Path | `engine/src/text/opentype_font.cpp` |
| C++ guides | [Fonts and import](../guides/fonts-and-import.md), [Text](../guides/index.md) |

## Syntax

```cpp
struct CONJURE_API face_metrics
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">ascender</code></td><td><code class="signature"><a href="../../core/types.html#symbol-i16">i16</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">descender</code></td><td><code class="signature"><a href="../../core/types.html#symbol-i16">i16</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">unitsPerEm</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u16">u16</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `line_ratio` {#function-line-ratio}

<div class="function-declaration" id="function-line-ratio-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-f32">f32</a> line_ratio() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>(ascender - descender) / <code>unitsPerEm</code>: the face&#x27;s ImGui size per pixel of em; 0 for unusable metrics.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
