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
| C++ guides | [Fonts and import](../guides/fonts-and-import.md), [Text](../guides/index.md) |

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
<tr><td>private</td><td><code class="signature">m<wbr>Character<wbr>Map<wbr>Rule</code></td><td><code class="signature"><a href="../opentype-font.html#symbol-character-map-rule">character_map_rule</a></code></td><td><code class="signature">character_<wbr>map_<wbr>rule::<wbr>STB_<wbr>TRUETYPE</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Character<wbr>Map<wbr>Table</code></td><td><code class="signature"><a href="font-table.html">font_table</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mData</code></td><td><code class="signature">std::vector&lt;std::byte&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mGlyphCount</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u16">u16</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mGposKerning</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Horizontal<wbr>Metrics</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Kerning<wbr>Subtables</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr>std::<wbr>pair&lt;<wbr>u32,<wbr> <a href="../../core/types.html#symbol-u16">u16</a>&gt;&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Kern<wbr>Pair<wbr>Count</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mKernPairs</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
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

#### `characters` {#function-characters}

<div class="function-declaration" id="function-characters-1"><pre><code>[[<span class="na">nodiscard</span>]] std::vector&lt;std::pair&lt;char32_t, <a href="../../core/types.html#symbol-u16">u16</a>&gt;&gt; characters() <span class="k">const</span>;</code></pre></div>

<p>Every character of the character map&#x27;s segments or groups that <code><a href="#function-glyph-for-1">glyph_for</a>()</code> gives a glyph other than 0, ascending, with that glyph.</p>

#### `data` {#function-data}

<div class="function-declaration" id="function-data-1"><pre><code>[[<span class="na">nodiscard</span>]] std::span&lt;<span class="k">const</span> std::byte&gt; data() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `glyph_count` {#function-glyph-count}

<div class="function-declaration" id="function-glyph-count-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u16">u16</a> glyph_count() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `glyph_for` {#function-glyph-for}

<div class="function-declaration" id="function-glyph-for-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u16">u16</a> glyph_for(
    char32_t character) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The glyph the character map gives a character, by the rule <code><a href="#function-parse-1">parse</a>()</code> was given (see the header comment); 0 (.notdef) when it maps none, maps one the font does not have, or the lookup would leave the map.</p>

#### `has_kerning` {#function-has-kerning}

<div class="function-declaration" id="function-has-kerning-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> has_kerning() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when the font kerns: its GPOS table has a <code>kern</code> feature with lookups, or its <code>kern</code> table a horizontal format 0 subtable with pairs (see the header comment).</p>

#### `kerning` {#function-kerning}

<div class="function-declaration" id="function-kerning-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-i16">i16</a> kerning(
    <a href="../../core/types.html#symbol-u16">u16</a> left,
    <a href="../../core/types.html#symbol-u16">u16</a> right) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The kerning between two glyphs, in font units, added to the left glyph&#x27;s advance when <code>right</code> follows it (see the header comment for the source); 0 when the font does not kern the pair. Saturates at the <code><a href="../../core/types.html#symbol-i16">i16</a></code> range.</p>

#### `kerning_pairs` {#function-kerning-pairs}

<div class="function-declaration" id="function-kerning-pairs-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;std::vector&lt;<a href="glyph-kerning.html">glyph_kerning</a>&gt;&gt; kerning_pairs(
    std::span&lt;<span class="k">const</span> <a href="../../core/types.html#symbol-u16">u16</a>&gt; glyphs) <span class="k">const</span>;</code></pre></div>

<p>The kerning of every ordered pair of <code>glyphs</code> that <code><a href="#function-kerning-1">kerning</a>()</code> does not give 0, exactly as it gives it: left glyphs in list order, and for each the right glyphs in list order. It reads each GPOS pair adjustment subtable&#x27;s coverage and classes once per glyph, where a <code><a href="#function-kerning-1">kerning</a>()</code> call per pair reads them again for every pair, so an importer fills a whole glyph set&#x27;s kerning with it. <code>OUT_OF_RANGE</code>, with a sentence saying why, when that would take more than <code>MAX_KERNING_READS</code>.</p>

#### `metrics` {#function-metrics}

<div class="function-declaration" id="function-metrics-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="face-metrics.html">face_metrics</a> &amp;metrics() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `parse` {#function-parse}

<div class="function-declaration" id="function-parse-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="../../core/result/result.html">core::result</a>&lt;<a href="opentype-font.html">opentype_font</a>&gt; parse(
    std::vector&lt;std::byte&gt; data,
    <a href="../opentype-font.html#symbol-character-map-rule">character_map_rule</a> rule = character_map_rule::STB_TRUETYPE,
    <a href="../opentype-font.html#symbol-kerning-tables">kerning_tables</a> kerning = kerning_tables::READ);</code></pre></div>

<p>Parses font data: <code>INVALID_ARGUMENT</code> with a sentence saying what is wrong when it is not a single sfnt font (collections are refused), its directory or a table lies outside it, head, hhea, hmtx, maxp or cmap is missing or short, or it has no Unicode character map of format 4 or 12 that fits. <code>rule</code> is how <code><a href="#function-glyph-for-1">glyph_for</a>()</code> and <code><a href="#function-characters-1">characters</a>()</code> read a format 4 map. With <code>kerning</code> <code>READ</code>, damaged kerning is refused too.</p>

#### `table` {#function-table}

<div class="function-declaration" id="function-table-1"><pre><code>[[<span class="na">nodiscard</span>]] std::span&lt;<span class="k">const</span> std::byte&gt; table(
    <a href="../../core/types.html#symbol-u32">u32</a> tag) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The bytes of a table; empty when the font has none.</p>

### Private

#### `pair_adjustment` {#function-pair-adjustment}

<div class="function-declaration" id="function-pair-adjustment-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> pair_adjustment(
    <a href="../../core/types.html#symbol-u32">u32</a> subtable,
    <a href="../../core/types.html#symbol-u16">u16</a> left,
    <a href="../../core/types.html#symbol-u16">u16</a> right,
    <a href="../../core/types.html#symbol-i32">i32</a> &amp;outValue) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `parse_gpos_kerning` {#function-parse-gpos-kerning}

<div class="function-declaration" id="function-parse-gpos-kerning-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; parse_gpos_kerning();</code></pre></div>

#### `parse_kern_table` {#function-parse-kern-table}

<div class="function-declaration" id="function-parse-kern-table-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; parse_kern_table();</code></pre></div>

## Operator Overloads

### Public

#### `operator=` {#operator-3d}

<div class="function-declaration" id="operator-3d-1"><pre><code><a href="opentype-font.html">opentype_font</a> &amp;<span class="k">operator</span>=(
    <a href="opentype-font.html">opentype_font</a> &amp;&amp;) <span class="k">noexcept</span> = <span class="k">default</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
