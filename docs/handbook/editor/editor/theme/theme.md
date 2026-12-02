---
kind: struct
---

[Editor](../../../editor.md) → [User Interface](../../user-interface.md) → [theme.h](../theme.md)

# theme
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::editor` |
| Include File Path | `engine/include/conjure/editor/theme.h` |
| Source File Path | `engine/src/editor/core/theme.cpp` |
| API ↗ | [Fonts and code ligatures](../../../../api/editor/fonts.md), [The editor](../../../../api/editor/index.md), [Themes](../../../../api/editor/themes.md) |

## Syntax

```cpp
struct theme
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">base</code></td><td><code class="signature">std::string</code></td><td><code class="signature">std::<wbr>string(DARK_<wbr>THEME_<wbr>BASE)</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">chrome</code></td><td><code class="signature"><a href="theme-chrome.html">theme_chrome</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">colours</code></td><td><code class="signature"><a href="theme-colours.html">theme_colours</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">fonts</code></td><td><code class="signature"><a href="theme-fonts.html">theme_fonts</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">metrics</code></td><td><code class="signature"><a href="theme-metrics.html">theme_metrics</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">name</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>



## Operator Overloads

### Public

#### `operator==` {#operator-3d--3d}

<div class="function-declaration" id="operator-3d--3d-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> <span class="k">operator</span>==(
    <span class="k">const</span> <a href="theme.html">theme</a> &amp;) <span class="k">const</span> = <span class="k">default</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
