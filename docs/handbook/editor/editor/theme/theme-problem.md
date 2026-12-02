---
kind: struct
---

[Editor](../../../editor.md) → [User Interface](../../user-interface.md) → [theme.h](../theme.md)

# theme_problem
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::editor` |
| Include File Path | `engine/include/conjure/editor/theme.h` |
| Source File Path | `engine/src/editor/core/theme.cpp` |
| API ↗ | [Fonts and code ligatures](../../../../api/editor/fonts.md), [The editor](../../../../api/editor/index.md), [Themes](../../../../api/editor/themes.md) |

## Syntax

```cpp
struct theme_problem
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">message</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">path</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">rule</code></td><td><code class="signature"><a href="../theme.html#symbol-theme-rule">theme_rule</a></code></td><td><code class="signature">theme_<wbr>rule::<wbr>DOCUMENT</code></td><td></td></tr>
</tbody>
</table>



## Operator Overloads

### Public

#### `operator==` {#operator-3d--3d}

<div class="function-declaration" id="operator-3d--3d-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> <span class="k">operator</span>==(
    <span class="k">const</span> <a href="theme-problem.html">theme_problem</a> &amp;) <span class="k">const</span> = <span class="k">default</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
