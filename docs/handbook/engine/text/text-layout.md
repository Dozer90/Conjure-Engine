---
kind: header
---

[Engine](../../engine.md) → [Text](../text.md)

# text_layout.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/text/text_layout.h` |
| C++ guides | [Fonts and import](guides/fonts-and-import.md), [Text](guides/index.md), [Laying out text](guides/laying-out-text.md) |

<p>The font family a font document cooks to, and this build&#x27;s text layout: one line, one style, kerned, no fallback chain and no wrapping. <code>layout()</code> turns a run into positioned glyphs and <code>measure()</code> gives its box without the glyphs; both read a fixed-capacity cache, so a steady frame allocates nothing (22.2). The cooked payload is shared: a glyph pool face keeps a strong reference to it, so a hot reload that retires the payload never frees the bytes under a frame that still draws them; a laid-out run holds glyph ids only.</p>

## Structs

| File | Description |
|---|---|
| [`font_licence_record`](text-layout/font-licence-record.md) | The licence record a cooked family carries (12.1.10): what the export inspector reads and the notices print. Its strings view the family&#x27;s payload: valid while the family, or a copy of it, is held. |
| [`laid_out_text`](text-layout/laid-out-text.md) | A run&#x27;s glyphs and box, owned by the cache: valid until the next <code>layout()</code> or <code>measure()</code> on that cache. |
| [`layout_cache::entry`](text-layout/layout-cache-entry.md) |  |
| [`layout_request`](text-layout/layout-request.md) | What <code>layout()</code> and <code>measure()</code> set: text in one style on one line, UTF-8 in char storage as the UI store holds it (validated). Text past <code>maxWidthPx</code> is cut at a glyph boundary and the result says so; this build neither wraps nor adds an ellipsis. <code>maxWidthPx</code> 0 means no limit, not no room: a caller whose box is 0 pixels wide or less lays nothing out rather than asking for 0. A <code>maxWidthPx</code> that is negative or not finite is refused. |
| [`line_metrics`](text-layout/line-metrics.md) | Vertical metrics of a family at one pixel size (12.1.4): the ascender above the baseline, the descender below it (negative), and the distance from one baseline to the next. |
| [`positioned_glyph`](text-layout/positioned-glyph.md) | A laid-out glyph: its id, its pen position on the line (pixels from the run&#x27;s origin, kerning applied) and the <code><a href="../core/types.html#symbol-byte">byte</a></code> offset of the character it came from. |
| [`text_metrics`](text-layout/text-metrics.md) | A run&#x27;s box: its size (width to the last advance, height one line), its baseline from the top, and whether <code>maxWidthPx</code> cut it. |
| [`text_style`](text-layout/text-style.md) | How a run is set: its family and size (12.2). add weight, style, tracking and features. |

## Classes

| File | Description |
|---|---|
| [`font_family`](text-layout/font-family.md) | A font document&#x27;s cooked payload (asset type &quot;<code>conjure.text.font</code>&quot;): the regular face&#x27;s font program, its character map, advances, kerning and line metrics, and the document&#x27;s render settings. Read-only and shared; copies share one payload. The empty family is the tofu fallback: every character draws the missing-glyph box. |
| [`layout_cache`](text-layout/layout-cache.md) | The runs laid out recently, keyed by text, family identity, size and width limit: a fixed number of entries reused least recently used first, so eviction allocates nothing once each entry has held its longest run. Main thread only. A moved-from cache may only be assigned to or destroyed. |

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
