---
kind: struct
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [record.h](../record.md)

# kit::record_item
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/record.h` |
| Source File Path | `engine/src/editor/kit/record.cpp` |
| C++ guides | [The editor](../../guides/index.md), [The widget kit](../../guides/widget-kit.md) |

## Syntax

```cpp
struct record_item
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">bounds</code></td><td><code class="signature"><a href="../layout/kit-rect.html">rect</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">fill</code></td><td><code class="signature"><a href="../tokens.html#symbol-kit-colour-token">colour_token</a></code></td><td><code class="signature">colour_<wbr>token::<wbr>CLEAR</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">id</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">keyLength</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">keyOffset</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">kind</code></td><td><code class="signature"><a href="../record.html#symbol-kit-widget-kind">widget_kind</a></code></td><td><code class="signature">widget_<wbr>kind::<wbr>CUSTOM</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">line</code></td><td><code class="signature"><a href="../tokens.html#symbol-kit-colour-token">colour_token</a></code></td><td><code class="signature">colour_<wbr>token::<wbr>CLEAR</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">role</code></td><td><code class="signature"><a href="../tokens.html#symbol-kit-type-role">type_role</a></code></td><td><code class="signature">type_role::BODY</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">state</code></td><td><code class="signature"><a href="../record.html#symbol-kit-item-state-flags">item_state_flags</a></code></td><td><code class="signature">item_<wbr>state_<wbr>flags::<wbr>NONE</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">text</code></td><td><code class="signature"><a href="../tokens.html#symbol-kit-colour-token">colour_token</a></code></td><td><code class="signature">colour_<wbr>token::<wbr>CLEAR</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">textLength</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">textOffset</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">textWhole</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `has` {#function-has}

<div class="function-declaration" id="function-has-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> has(
    <a href="../record.html#symbol-kit-item-state-flags">item_state_flags</a> flag) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when <code>state</code> holds every bit of <code>flag</code>.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
