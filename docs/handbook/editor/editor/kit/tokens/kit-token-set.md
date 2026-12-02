---
kind: struct
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [tokens.h](../tokens.md)

# kit::token_set
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/tokens.h` |
| Source File Path | `engine/src/editor/kit/tokens.cpp` |
| API ↗ | [The editor](../../../../../api/editor/index.md), [The widget kit](../../../../../api/editor/widget-kit.md) |

## Syntax

```cpp
struct CONJURE_API token_set
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">colours</code></td><td><code class="signature">std::<wbr>array&lt;<wbr>theme_<wbr>colour,<wbr> COLOUR_<wbr>TOKEN_<wbr>COUNT&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">fills</code></td><td><code class="signature">std::<wbr>array&lt;<wbr>theme_<wbr>fill,<wbr> FILL_<wbr>TOKEN_<wbr>COUNT&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">fonts</code></td><td><code class="signature"><a href="../../theme/theme-fonts.html">theme_fonts</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">metrics</code></td><td><code class="signature">std::<wbr>array&lt;<wbr>f32,<wbr> METRIC_<wbr>COUNT&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">scale</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">1.0</span>f</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `colour` {#function-colour}

<div class="function-declaration" id="function-colour-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../../theme/theme-colour.html">theme_colour</a> &amp;colour(
    <a href="../tokens.html#symbol-kit-colour-token">colour_token</a> token) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The colour of a token (<code>CLEAR</code> for values outside the enumeration).</p>

#### `fill` {#function-fill}

<div class="function-declaration" id="function-fill-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../../theme/theme-fill.html">theme_fill</a> &amp;fill(
    <a href="../tokens.html#symbol-kit-fill-token">fill_token</a> token) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>A chrome fill (the title fill for values outside the enumeration).</p>

#### `px` {#function-px}

<div class="function-declaration" id="function-px-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-f32">f32</a> px(
    <a href="../tokens.html#symbol-kit-metric">metric</a> size) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>A metric in pixels at this scale (0 for values outside the enumeration).</p>

## Operator Overloads

### Public

#### `operator==` {#operator-3d--3d}

<div class="function-declaration" id="operator-3d--3d-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> <span class="k">operator</span>==(
    <span class="k">const</span> <a href="kit-token-set.html">token_set</a> &amp;) <span class="k">const</span> = <span class="k">default</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
