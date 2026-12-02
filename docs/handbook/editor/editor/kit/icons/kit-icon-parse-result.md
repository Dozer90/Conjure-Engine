---
kind: struct
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [icons.h](../icons.md)

# kit::icon_parse_result
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/icons.h` |
| Source File Path | `engine/src/editor/kit/icons.cpp` |
| API ↗ | [The editor](../../../../../api/editor/index.md), [The widget kit](../../../../../api/editor/widget-kit.md) |

## Syntax

```cpp
struct icon_parse_result
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">problems</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="kit-icon-problem.html">icon_<wbr>problem</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">value</code></td><td><code class="signature"><a href="kit-icon-definition.html">icon_definition</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `ok` {#function-ok}

<div class="function-declaration" id="function-ok-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> ok() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
