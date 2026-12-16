---
kind: struct
---

[Engine](../../../engine.md) → [Text](../../text.md) → [font_document.h](../font-document.md)

# font_document
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::text` |
| Include File Path | `engine/include/conjure/text/font_document.h` |
| Source File Path | `engine/src/text/font_document.cpp` |
| C++ guides | [Fonts and import](../guides/fonts-and-import.md), [Text](../guides/index.md) |

## Syntax

```cpp
struct CONJURE_API font_document
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">atlas</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr><a href="font-atlas.html">font_<wbr>atlas</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">faces</code></td><td><code class="signature"><a href="font-faces.html">font_faces</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">glyphs</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr><a href="font-glyphs.html">font_<wbr>glyphs</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">licence</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr><a href="font-licence.html">font_<wbr>licence</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">name</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr>std::<wbr>string&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">notes</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr>std::<wbr>string&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">render</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr><a href="font-render-settings.html">font_<wbr>render_<wbr>settings</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `effective_glyph_sets` {#function-effective-glyph-sets}

<div class="function-declaration" id="function-effective-glyph-sets-1"><pre><code>[[<span class="na">nodiscard</span>]] std::vector&lt;<a href="../font-document.html#symbol-font-glyph-set">font_glyph_set</a>&gt; effective_glyph_sets() <span class="k">const</span>;</code></pre></div>

#### `effective_hinting` {#function-effective-hinting}

<div class="function-declaration" id="function-effective-hinting-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../font-document.html#symbol-font-hinting">font_hinting</a> effective_hinting() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `effective_licence_type` {#function-effective-licence-type}

<div class="function-declaration" id="function-effective-licence-type-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../font-document.html#symbol-font-licence-type">font_licence_type</a> effective_licence_type() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `effective_mode` {#function-effective-mode}

<div class="function-declaration" id="function-effective-mode-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../font-document.html#symbol-font-render-mode">font_render_mode</a> effective_mode() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The settings with their defaults applied (<code>DYNAMIC</code>, <code>LIGHT</code>, <code>DEFAULT_SUBPIXEL_BELOW_PX</code>, <code>LATIN_1</code> and <code>GENERAL_PUNCTUATION</code>, <code>UNDECLARED</code>).</p>

#### `effective_subpixel_below_px` {#function-effective-subpixel-below-px}

<div class="function-declaration" id="function-effective-subpixel-below-px-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u32">u32</a> effective_subpixel_below_px() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

## Operator Overloads

### Public

#### `operator==` {#operator-3d--3d}

<div class="function-declaration" id="operator-3d--3d-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> <span class="k">operator</span>==(
    <span class="k">const</span> <a href="font-document.html">font_document</a> &amp;) <span class="k">const</span> = <span class="k">default</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
