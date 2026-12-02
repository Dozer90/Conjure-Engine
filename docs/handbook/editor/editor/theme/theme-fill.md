---
kind: struct
---

[Editor](../../../editor.md) → [User Interface](../../user-interface.md) → [theme.h](../theme.md)

# theme_fill
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::editor` |
| Include File Path | `engine/include/conjure/editor/theme.h` |
| Source File Path | `engine/src/editor/core/theme.cpp` |
| API ↗ | [Fonts and code ligatures](../../../../api/editor/fonts.md), [The editor](../../../../api/editor/index.md), [Themes](../../../../api/editor/themes.md) |

## Syntax

```cpp
struct theme_fill
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">angle</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">180.0</span>f</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">centre</code></td><td><code class="signature"><a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a></code></td><td><code class="signature"><a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::<wbr>vec2</a>(<span class="mi">0.5</span>f,<wbr> <span class="mi">0.5</span>f)</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">colour</code></td><td><code class="signature"><a href="theme-colour.html">theme_colour</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">kind</code></td><td><code class="signature"><a href="../theme.html#symbol-theme-fill-kind">theme_fill_kind</a></code></td><td><code class="signature">theme_<wbr>fill_<wbr>kind::<wbr>FLAT</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">stops</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="theme-gradient-stop.html">theme_<wbr>gradient_<wbr>stop</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>



## Operator Overloads

### Public

#### `operator==` {#operator-3d--3d}

<div class="function-declaration" id="operator-3d--3d-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> <span class="k">operator</span>==(
    <span class="k">const</span> <a href="theme-fill.html">theme_fill</a> &amp;) <span class="k">const</span> = <span class="k">default</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
