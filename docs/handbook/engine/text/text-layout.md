---
kind: header
---

[Engine](../../engine.md) → [Text](../text.md)

# text_layout.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/text/text_layout.h` |
| C++ guides | [Fonts and import](guides/fonts-and-import.md), [Text](guides/index.md), [Laying out text](guides/laying-out-text.md) |

<p>The font family a font document cooks to, and this build&#x27;s text layout: one style, kerned, left to right, each character from the first family of the chain that has it, in lines that wrap at a width, and cut, ended with an ellipsis or shrunk when they do not fit. <code>layout()</code> turns a run into lines of positioned glyphs and <code>measure()</code> gives its box without them; both read a fixed-capacity cache, so a steady frame allocates nothing (22.2). The cooked payload is shared: a glyph pool face keeps a strong reference to it, so a hot reload that retires the payload never frees the bytes under a frame that still draws them; a laid-out run holds glyph ids and places in the chain only.</p>

## Structs

| File | Description |
|---|---|
| [`font_chain_glyph`](text-layout/font-chain-glyph.md) | The glyph a chain of families draws a character with (<code>font_family::find_in_chain</code>). |
| [`font_licence_record`](text-layout/font-licence-record.md) | The licence record a cooked family carries: what the export inspector reads and the notices print. Its strings view the family&#x27;s payload: valid while the family, or a copy of it, is held. |
| [`laid_out_text`](text-layout/laid-out-text.md) | A run&#x27;s glyphs in line order, its lines and its box, owned by the cache: valid until the next <code>layout()</code> or <code>measure()</code> on that cache. |
| [`layout_cache::entry`](text-layout/layout-cache-entry.md) |  |
| [`layout_cache::line_end`](text-layout/layout-cache-line-end.md) |  |
| [`layout_cache::missing_character`](text-layout/layout-cache-missing-character.md) |  |
| [`layout_request`](text-layout/layout-request.md) | What <code>layout()</code> and <code>measure()</code> set: text in one style, UTF-8 in char storage as the UI store holds it (validated). Every &quot;\n&quot;, &quot;\r\n&quot; and &quot;\r&quot; ends a line. While <code>unbounded</code> is set nothing limits a line&#x27;s width; without it no line is wider than <code>wrapWidth</code> pixels (to a 64th of one, for the rounding of the caller&#x27;s sums), and 0 is no room at all: no glyph fits. With <code>wrap</code> a longer line continues on the next one, broken after a space, after a hyphen inside a word or beside a CJK character, or inside a word that is wider than a line. Without it, and on the last line <code>maxLines</code> allows, <code>overflow</code> says what happens to the text that does not fit. |
| [`line_metrics`](text-layout/line-metrics.md) | Vertical metrics of a family at one pixel size: the ascender above the baseline, the descender below it (negative), and the distance from one baseline to the next. |
| [`positioned_glyph`](text-layout/positioned-glyph.md) | A laid-out glyph: its id, its pen position on its line (pixels from the line&#x27;s start, kerning applied), the <code><a href="../core/types.html#symbol-byte">byte</a></code> offset of the character it came from, the family it is a glyph of (<code>layout_cache::family_at</code>&#x27;s index, 0 the run&#x27;s own) and that family&#x27;s face. Glyph 0 is the missing glyph of the run&#x27;s own family. An ellipsis comes from the first character it stands for. A line end has no glyph, nor has a space a line has no room for. |
| [`text_line`](text-layout/text-line.md) | One line of a run: its glyphs, its width to the last advance (without the spaces it was wrapped after) and its baseline from the run&#x27;s top. Every line starts at 0; aligning them is the caller&#x27;s. |
| [`text_metrics`](text-layout/text-metrics.md) | A run&#x27;s box: its size (the widest line&#x27;s width, and a line&#x27;s height for each line), the first line&#x27;s baseline from the top, the number of lines (1 for an empty text), the part of the style&#x27;s size <code>SHRINK</code> set it at, and whether text was left out. The heights and the baselines are the run&#x27;s own family&#x27;s, whichever families draw it. |
| [`text_style`](text-layout/text-style.md) | How a run is set: its family, its size and its style (12.2). add tracking and features. A family of the chain without a face of the style draws its characters with its regular one. |

## Classes

| File | Description |
|---|---|
| [`font_family`](text-layout/font-family.md) | A font document&#x27;s cooked payload (asset type &quot;<code>conjure.text.font</code>&quot;): each face&#x27;s font program, character map, advances and kerning, the regular face&#x27;s line metrics, the document&#x27;s render settings, and the families its <code>fallback</code> list leads to. Read-only and shared; copies share one payload. The empty family is the tofu fallback: every character draws the missing-glyph box. A style the family has no face for answers as its regular face, which text of that style draws with; a glyph id belongs to the style it was asked with. |
| [`layout_cache`](text-layout/layout-cache.md) | The runs laid out recently, keyed by text, family identity, style, size and limits: a fixed number of entries reused least recently used first, so eviction allocates nothing once each entry has held its longest run. A fallback that reloads reloads the families that list it, so their identities change and their runs are laid out again. Main thread only. A moved-from cache may only be assigned to or destroyed. |

## Enumerations

### `overflow_mode` {#symbol-overflow-mode}

```cpp
enum class overflow_mode : u8 {
    CLIP,
    ELLIPSIS,
    SHRINK
};
```

What becomes of text that is larger than its limits (12.2): cut at the last glyph that fits, cut and ended with an ellipsis, or set smaller, down to <code>layout_request::minScale</code>, and cut only when that is still too large.

## Type Aliases

### `font_ref` {#symbol-font-ref}

```cpp
using font_ref = assets::asset_ref<font_family>;
```

A reference to a font document.

## Forward Declarations

### `detail::font_family_data` {#symbol-detail-font-family-data}

```cpp
struct font_family_data;
```

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-DEFAULT_LAYOUT_CACHE_ENTRIES"></a><code>DEFAULT_LAYOUT_CACHE_ENTRIES</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">1024</span></code> | Default capacity of a layout cache, in runs. |

## Macros

### `CONJURE_DECLARE_ASSET_TYPE` {#symbol-conjure-declare-asset-type}

```cpp
CONJURE_DECLARE_ASSET_TYPE(conjure::text::font_family, "conjure.text.font")
```

## Functions

### Public

#### `layout` {#function-layout}

<div class="function-declaration" id="function-layout-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">inline</span> <a href="../core/result/result.html">core::result</a>&lt;<a href="text-layout/laid-out-text.html">laid_out_text</a>&gt; layout(
    <a href="text-layout/layout-cache.html">layout_cache</a> &amp;cache,
    <span class="k">const</span> <a href="text-layout/layout-request.html">layout_request</a> &amp;request);</code></pre></div>

<p>The free forms the UI code calls (12.2): <code>cache.<a href="#function-layout-1">layout</a>(request)</code> and <code>cache.<a href="#function-measure-1">measure</a>(request)</code>.</p>

#### `measure` {#function-measure}

<div class="function-declaration" id="function-measure-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">inline</span> <a href="../core/result/result.html">core::result</a>&lt;<a href="text-layout/text-metrics.html">text_metrics</a>&gt; measure(
    <a href="text-layout/layout-cache.html">layout_cache</a> &amp;cache,
    <span class="k">const</span> <a href="text-layout/layout-request.html">layout_request</a> &amp;request);</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
