---
kind: struct
---

[Editor](../../../editor.md) → [User Interface](../../user-interface.md) → [theme.h](../theme.md)

# theme_colour
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::editor` |
| Include File Path | `engine/include/conjure/editor/theme.h` |
| Source File Path | `engine/src/editor/core/theme.cpp` |
| API ↗ | [Fonts and code ligatures](../../../../api/editor/fonts.md), [The editor](../../../../api/editor/index.md), [Themes](../../../../api/editor/themes.md) |

## Syntax

```cpp
struct theme_colour
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">a</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u8">u8</a></code></td><td><code class="signature"><span class="mi">255</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">b</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u8">u8</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">g</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u8">u8</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">r</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u8">u8</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `is_opaque` {#function-is-opaque}

<div class="function-declaration" id="function-is-opaque-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">constexpr</span> <span class="k">bool</span> is_opaque() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

## Operator Overloads

### Public

#### `operator==` {#operator-3d--3d}

<div class="function-declaration" id="operator-3d--3d-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> <span class="k">operator</span>==(
    <span class="k">const</span> <a href="theme-colour.html">theme_colour</a> &amp;) <span class="k">const</span> = <span class="k">default</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
