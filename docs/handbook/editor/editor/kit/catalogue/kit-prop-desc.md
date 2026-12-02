---
kind: struct
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [catalogue.h](../catalogue.md)

# kit::prop_desc
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/catalogue.h` |
| Source File Path | `engine/src/editor/kit/catalogue.cpp` |
| API ↗ | [The editor](../../../../../api/editor/index.md), [The widget kit](../../../../../api/editor/widget-kit.md) |

## Syntax

```cpp
struct prop_desc
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">defaultValue</code></td><td><code class="signature">std::string_view</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">flags</code></td><td><code class="signature"><a href="../catalogue.html#symbol-kit-prop-flags">prop_flags</a></code></td><td><code class="signature">prop_flags::NONE</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">kind</code></td><td><code class="signature"><a href="../catalogue.html#symbol-kit-prop-kind">prop_kind</a></code></td><td><code class="signature">prop_<wbr>kind::<wbr>STRING</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">name</code></td><td><code class="signature">std::string_view</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">summary</code></td><td><code class="signature">std::string_view</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">values</code></td><td><code class="signature">std::<wbr>span&lt;<wbr><span class="k">const</span> std::<wbr>string_<wbr>view&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `has` {#function-has}

<div class="function-declaration" id="function-has-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">constexpr</span> <span class="k">bool</span> has(
    <a href="../catalogue.html#symbol-kit-prop-flags">prop_flags</a> flag) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when <code>flags</code> holds every bit of <code>flag</code>.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
