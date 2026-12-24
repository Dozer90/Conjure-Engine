---
kind: struct
---

[Engine](../../../engine.md) → [Text](../../text.md) → [text_layout.h](../text-layout.md)

# layout_cache::missing_character
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::text` |
| Include File Path | `engine/include/conjure/text/text_layout.h` |
| Source File Path | N/A |
| C++ guides | [Fonts and import](../guides/fonts-and-import.md), [Text](../guides/index.md), [Laying out text](../guides/laying-out-text.md) |

## Syntax

```cpp
struct missing_character
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">character</code></td><td><code class="signature">char32_t</code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">family</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
</tbody>
</table>



## Operator Overloads

### Public

#### `operator==` {#operator-3d--3d}

<div class="function-declaration" id="operator-3d--3d-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> <span class="k">operator</span>==(
    <span class="k">const</span> <a href="layout-cache-missing-character.html">missing_character</a> &amp;) <span class="k">const</span> <span class="k">noexcept</span> = <span class="k">default</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
