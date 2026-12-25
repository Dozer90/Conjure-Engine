---
kind: header
---

[Engine](../../engine.md) → [Text](../text.md)

# opentype_font.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/text/opentype_font.h` |
| C++ guides | [Fonts and import](guides/fonts-and-import.md), [Text](guides/index.md) |

<p>A parsed font that owns its bytes. Movable, not copyable.</p>

## Structs

| File | Description |
|---|---|
| [`face_metrics`](opentype-font/face-metrics.md) | The vertical metrics <code>stb_truetype</code> scales a font by (hhea ascender and descender) and the em: a font baked at ImGui size S has S pixels from ascender to descender, so an em of E pixels needs S = E * <code>line_ratio()</code>. |
| [`font_table`](opentype-font/font-table.md) | Where one table lies in the font data. |
| [`glyph_kerning`](opentype-font/glyph-kerning.md) | The kerning of one ordered glyph pair, in font units: what <code>opentype_font::kerning</code> gives <code>left</code> then <code>right</code>. |

## Classes

| File | Description |
|---|---|
| [`opentype_font`](opentype-font/opentype-font.md) | A parsed font that owns its bytes. Movable, not copyable. |

## Enumerations

### `character_map_rule` {#symbol-character-map-rule}

```cpp
enum class character_map_rule : u8 {
    STB_TRUETYPE = 0,   // as ImGui's rasteriser reads it, for text that ImGui draws
    OPENTYPE            // as the specification defines it, for text whose glyph ids the engine chooses
};
```

How a format 4 character map is read. The two agree on a map whose search fields are right and whose glyphIdArray segments have an idDelta of 0, as most fonts&#x27; are.

### `kerning_tables` {#symbol-kerning-tables}

```cpp
enum class kerning_tables : u8 {
    READ = 0,           // and refuses a font whose kerning is damaged
    SKIP                // for text drawn without kerning: kerning() is 0, whatever the tables hold
};
```

Whether <code>parse()</code> reads a font&#x27;s kerning.

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-MAX_KERNING_READS"></a><code>MAX_KERNING_READS</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u64">u64</a></code> | <code class="signature"><a href="../core/types.html#symbol-u64">u64</a>{<span class="mi">1</span>} &lt;&lt; <span class="mi">28</span></code> | The most subtable reads <code>opentype_font::kerning_pairs</code> makes: the pair adjustment subtables times the ordered pairs of the glyphs it is given. That is 256 subtables for 1024 glyphs, several times what a large family needs and a few seconds at worst. |
| <a id="variable-MAX_KERNING_SUBTABLES"></a><code>MAX_KERNING_SUBTABLES</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">4096</span></code> | The most subtables the lookups of the GPOS <code>kern</code> feature may list, those the reader skips included. A font listing more is refused, so the work of the parse and of a kerning query stays bounded whatever a hostile file&#x27;s offsets alias (Inter 4.1 needs a few dozen). |
| <a id="variable-MAX_UNITS_PER_EM"></a><code>MAX_UNITS_PER_EM</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u16">u16</a></code> | <code class="signature"><span class="mi">16384</span></code> |  |
| <a id="variable-MIN_UNITS_PER_EM"></a><code>MIN_UNITS_PER_EM</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u16">u16</a></code> | <code class="signature"><span class="mi">16</span></code> | The range OpenType allows for <code>head.unitsPerEm</code>. A smaller em would make one font unit many pixels, so an outline box could grow past what any atlas holds; both readers refuse a font outside it. |
| <a id="variable-NO_GLYPH"></a><code>NO_GLYPH</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u16">u16</a></code> | <code class="signature"><span class="mi">0</span>xFFFF</code> | A glyph id no font has: glyph counts stop at 65535, so ids stop at 65534. The kit maps characters outside its baked ranges to it, so no substitution rule ever matches them. |

## Functions

### Public

#### `format12_glyph` {#function-format12-glyph}

<div class="function-declaration" id="function-format12-glyph-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/types.html#symbol-u32">u32</a> format12_glyph(
    std::span&lt;<span class="k">const</span> std::byte&gt; table,
    <a href="../core/types.html#symbol-u64">u64</a> subtable,
    <a href="../core/types.html#symbol-u64">u64</a> groupCount,
    char32_t character) <span class="k">noexcept</span>;</code></pre></div>

<p>The glyph a format 12 character map subtable gives a character, found the way <code>stbtt_FindGlyphIndex</code> finds it (a binary search over the groups, whatever their order) and computed in its 32 bits; 0 for an unmapped character. The caller has checked that the <code>groupCount</code> groups lie in the table.</p>

#### `format4_glyph` {#function-format4-glyph}

<div class="function-declaration" id="function-format4-glyph-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> format4_glyph(
    std::span&lt;<span class="k">const</span> std::byte&gt; table,
    <a href="../core/types.html#symbol-u64">u64</a> subtable,
    char32_t character,
    <a href="../core/types.html#symbol-u16">u16</a> &amp;outGlyph,
    <a href="opentype-font.html#symbol-character-map-rule">character_map_rule</a> rule = character_map_rule::STB_TRUETYPE) <span class="k">noexcept</span>;</code></pre></div>

<p>The glyph a format 4 character map subtable (at <code>subtable</code> inside <code>table</code>, the cmap table) gives a character. <code>STB_TRUETYPE</code> computes it the way <code>stb_truetype</code>&#x27;s <code>stbtt_FindGlyphIndex</code> does: a binary search driven by the header&#x27;s searchRange, entrySelector and rangeShift, whatever their values, then the segment it lands on, and a glyph read from glyphIdArray taken as it is. <code>OPENTYPE</code> searches the segments by their count for the first that ends at or after the character, whatever those three fields say, and adds the segment&#x27;s idDelta, modulo 65536, to a glyphIdArray entry other than 0. 0 for an unmapped character. False when a read it takes would leave the table (<code>outGlyph</code> is then 0).</p>

#### `read_face_metrics` {#function-read-face-metrics}

<div class="function-declaration" id="function-read-face-metrics-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<a href="opentype-font/face-metrics.html">face_metrics</a>&gt; read_face_metrics(
    std::span&lt;<span class="k">const</span> std::byte&gt; data);</code></pre></div>

<p>The head and hhea metrics of a font file; <code>INVALID_ARGUMENT</code> when the tables are missing or too short, the em is outside <code>MIN_UNITS_PER_EM</code> to <code>MAX_UNITS_PER_EM</code>, or the line height is 0.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
