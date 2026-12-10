---
kind: class
---

[Engine](../../../engine.md) → [Text](../../text.md) → [opentype_font.h](../opentype-font.md)

# opentype_font
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::text` |
| Include File Path | `engine/include/conjure/text/opentype_font.h` |
| Source File Path | `engine/src/text/opentype_font.cpp` |
| API ↗ | [Text](../../../../api/text/index.md) |

## Syntax

```cpp
class CONJURE_API opentype_font
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">opentype_font();</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">opentype_font(
    <a href="opentype-font.html">opentype_font</a> &amp;&amp;) <span class="k">noexcept</span> = <span class="k">default</span>;</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~opentype_font();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">m<wbr>Character<wbr>Map</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Character<wbr>Map<wbr>Format</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u16">u16</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Character<wbr>Map<wbr>Table</code></td><td><code class="signature"><a href="font-table.html">font_table</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mData</code></td><td><code class="signature">std::vector&lt;std::byte&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mGlyphCount</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u16">u16</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Horizontal<wbr>Metrics</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLongMetrics</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u16">u16</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMetrics</code></td><td><code class="signature"><a href="face-metrics.html">face_metrics</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTables</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr>std::<wbr>pair&lt;<wbr>u32,<wbr> <a href="font-table.html">font_<wbr>table</a>&gt;&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `advance` {#function-advance}

<div class="function-declaration" id="function-advance-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u16">u16</a> advance(
    <a href="../../core/types.html#symbol-u16">u16</a> glyph) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The advance width of a glyph in font units (hmtx); 0 for a glyph the font does not have.</p>

#### `data` {#function-data}

<div class="function-declaration" id="function-data-1"><pre><code>[[<span class="na">nodiscard</span>]] std::span&lt;<span class="k">const</span> std::byte&gt; data() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `glyph_count` {#function-glyph-count}

<div class="function-declaration" id="function-glyph-count-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u16">u16</a> glyph_count() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `glyph_for` {#function-glyph-for}

<div class="function-declaration" id="function-glyph-for-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u16">u16</a> glyph_for(
    char32_t character) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The glyph the character map gives a character, as <code>stb_truetype</code> computes it (see the header comment); 0 (.notdef) when it maps none, maps one the font does not have, or the lookup would leave the map.</p>

#### `metrics` {#function-metrics}

<div class="function-declaration" id="function-metrics-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="face-metrics.html">face_metrics</a> &amp;metrics() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `parse` {#function-parse}

<div class="function-declaration" id="function-parse-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="../../core/result/result.html">core::result</a>&lt;<a href="opentype-font.html">opentype_font</a>&gt; parse(
    std::vector&lt;std::byte&gt; data);</code></pre></div>

<p>Parses font data: <code>INVALID_ARGUMENT</code> with a sentence saying what is wrong when it is not a single sfnt font (collections are refused), its directory or a table lies outside it, head, hhea, hmtx, maxp or cmap is missing or short, or it has no Unicode character map of format 4 or 12 that fits.</p>

#### `table` {#function-table}

<div class="function-declaration" id="function-table-1"><pre><code>[[<span class="na">nodiscard</span>]] std::span&lt;<span class="k">const</span> std::byte&gt; table(
    <a href="../../core/types.html#symbol-u32">u32</a> tag) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The bytes of a table; empty when the font has none.</p>

## Operator Overloads

### Public

#### `operator=` {#operator-3d}

<div class="function-declaration" id="operator-3d-1"><pre><code><a href="opentype-font.html">opentype_font</a> &amp;<span class="k">operator</span>=(
    <a href="opentype-font.html">opentype_font</a> &amp;&amp;) <span class="k">noexcept</span> = <span class="k">default</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
