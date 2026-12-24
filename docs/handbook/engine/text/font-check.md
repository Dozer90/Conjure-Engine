---
kind: header
---

[Engine](../../engine.md) → [Text](../text.md)

# font_check.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/text/font_check.h` |
| C++ guides | [Text](guides/index.md) |

<p>The check a font file passes before a rasteriser reads it (moved from the editor kit&#x27;s font loader). ImGui&#x27;s rasteriser (<code>stb_truetype</code>) asserts on data it cannot read and reads unchecked offsets, so a file is refused, with a sentence saying why, when it is not a font, is truncated, is a collection, has CFF outlines (<code>stb_truetype</code> walks CFF data without bounds, so only TrueType outlines are read), or has no Unicode character map of format 4 or 12.</p>

## Structs

| File | Description |
|---|---|
| [`character_range`](font-check/character-range.md) | An inclusive range of characters. |

## Enumerations

### `font_outlines` {#symbol-font-outlines}

```cpp
enum class font_outlines : u8 {
    TRUE_TYPE = 0,      // 'glyf' only: stb_truetype
    TRUE_TYPE_OR_CFF    // also the 'CFF ' table of an OpenType .otf: FreeType
};
```

The outlines the caller&#x27;s rasteriser reads.

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-MAX_COMPOSITE_COMPONENTS"></a><code>MAX_COMPOSITE_COMPONENTS</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">65536</span></code> | The most components a composite glyph may expand to, each counted as often as it is drawn, and how deep composite glyphs may nest. The fonts people use stay below ten and four. |
| <a id="variable-MAX_COMPOSITE_DEPTH"></a><code>MAX_COMPOSITE_DEPTH</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">16</span></code> |  |

## Functions

### Public

#### `check_font_data` {#function-check-font-data}

<div class="function-declaration" id="function-check-font-data-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; check_font_data(
    std::span&lt;<span class="k">const</span> std::byte&gt; data,
    std::span&lt;<span class="k">const</span> <a href="font-check/character-range.html">character_range</a>&gt; characters,
    <a href="font-check.html#symbol-font-outlines">font_outlines</a> outlines = font_outlines::TRUE_TYPE,
    <a href="opentype-font.html#symbol-character-map-rule">character_map_rule</a> rule = character_map_rule::STB_TRUETYPE);</code></pre></div>

<p>Checks that a rasteriser can load the data and give every character of the ranges a glyph without reading outside it (see the header comment); <code>INVALID_ARGUMENT</code> with a sentence saying what is wrong otherwise. The ranges should hold some printable ASCII, which the check requires a glyph for. <code>rule</code> is how the caller gets its characters&#x27; glyphs: the one it gives <code>opentype_font::parse</code>, or the default where the rasteriser maps them itself.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
