---
kind: struct
---

[Editor](../../../editor.md) → [User Interface](../../user-interface.md) → [theme_library.h](../theme-library.md)

# theme_entry
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::editor` |
| Include File Path | `engine/include/conjure/editor/theme_library.h` |
| Source File Path | `engine/src/editor/core/theme_library.cpp` |
| API ↗ | [The editor](../../../../api/editor/index.md), [Themes](../../../../api/editor/themes.md) |

## Syntax

```cpp
struct theme_entry
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">builtIn</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">fileName</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">name</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">parsed</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">problems</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="../theme/theme-problem.html">theme_<wbr>problem</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">value</code></td><td><code class="signature"><a href="../theme/theme.html">theme</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `valid` {#function-valid}

<div class="function-declaration" id="function-valid-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> valid() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
