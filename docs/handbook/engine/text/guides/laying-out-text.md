[Engine](../../../engine.md) → [Text](../../text.md) → [Text](index.md)

# Laying out text
<!-- doc-template:guide -->

|---|---|
| Name | Laying out text |
| Module | Text |
| `#include` | `conjure/text/text_layout.h` |
| Overview | [Text](../../text.md) |

<!-- doc-content:purpose:start -->
Layout turns a run of UTF-8 text into glyphs with pen positions, and gives its box. `conjure/text/text_layout.h`
holds the `font_family` a font document cooks to and this build's layout: one line, one style, kerned, with no
fallback chain and no wrapping. Both `layout()` and `measure()` read a `layout_cache` of fixed size, so a steady
frame allocates nothing. Everything is in `namespace conjure::text`; [Fonts and import](fonts-and-import.md) covers
where a family comes from.
<!-- doc-content:purpose:end -->

## Syntax

<!-- doc-content:syntax:start -->
<a id="quick-example"></a>

```cpp
#include "conjure/text/text_layout.h"

#include <string_view>

using namespace conjure;
using namespace conjure::text;

// The width of a label's text at 16 px, through the cache the UI keeps for its whole life.
core::result<f32> text_width(layout_cache &cache, const font_family &family, std::string_view text) {
    layout_request request = {};
    request.text = text;
    request.style.family = family;
    request.style.sizePx = 16.0f;
    CONJURE_TRY_ASSIGN(const text_metrics metrics, measure(cache, request));
    return metrics.size.x;
}
```
<!-- doc-content:syntax:end -->

## At a glance

<!-- doc-content:at_a_glance:start -->
| You want to... | Use |
|---|---|
| Lay out a run and get its glyphs | `layout(cache, request)` or `cache.layout(request)` |
| Get a run's box without the glyphs | `measure(cache, request)` or `cache.measure(request)` |
| Stop a run at a width | `layout_request::maxWidthPx`; `text_metrics::truncated` says it was cut |
| Draw something while a font loads | nothing: the font type's fallback is the tofu family, which lays out boxes |
| Know a family's line height at a size | `font_family::metrics_at(sizePx)` |
| Tell two loads of a font apart | `font_family::identity()` |
| Forget every cached run | `layout_cache::clear()` |
<!-- doc-content:at_a_glance:end -->

## Variables and Properties

<!-- doc-content:variables:start -->
| Type | Fields |
|---|---|
| `text_style` | `family` (a `font_family`, the tofu family by default) and `sizePx` (the em in pixels, 16 by default) |
| `layout_request` | `text` (UTF-8, as the UI store holds it), `style`, and `maxWidthPx` (0: no limit, not no room) |
| `positioned_glyph` | `glyph` (the glyph id), `penX` (pixels from the run's origin, kerning applied) and `cluster` (the byte offset of the character it came from) |
| `text_metrics` | `size` (`x` to the end of the last advance, `y` one line high), `baseline` (from the top), `lineCount` (1 in this build) and `truncated` |
| `laid_out_text` | `glyphs`, a span the cache owns, and `metrics` |
| `line_metrics` | `ascender` above the baseline, `descender` below it (negative) and `lineHeight`, the distance from one baseline to the next, all in pixels |

Later versions add weight, style, tracking and features to `text_style`.
<!-- doc-content:variables:end -->

<!-- doc-content:body:start -->
## The font family

A `font_family` is the loaded form of a font document (asset type `"conjure.text.font"`). It is read-only and
shared: copies share one payload, so passing a family by value costs a reference count. `font_ref` is the
`assets::asset_ref<font_family>` that components and scripts hold.

| Accessor | Gives |
|---|---|
| `glyph_for(character)` | the glyph of a character of the family's glyph sets; 0, the missing glyph, for any other character, even one the face has |
| `advance(glyph)`, `kerning(left, right)` | font units; `units_per_em()` scales them to pixels |
| `metrics_at(sizePx)` | `line_metrics` at a size: the face's ascender and descender scaled by `sizePx / units_per_em()`, and their distance plus the face's line gap |
| `mode()`, `hinting()`, `subpixel_below_px()` | the document's render settings, which the glyph pool reads |
| `font_program()` | the face's TrueType or OpenType bytes, for the rasteriser |
| `licence()` | a `font_licence_record`: the type, the copyright line, the notice and the licence text |
| `data()` | the shared payload, for the glyph pool's strong reference |

`identity()` is a number naming one payload for the life of the process: a counter stamped when the payload is
loaded, never derived from its address. A reloaded payload that the allocator places where a freed one was still gets
a new identity, so the layout cache and the glyph pool, which key by it, never mistake a reload for the font they
cached. Copies have equal identities.

The **tofu family**, `font_family::create_fallback()` (also a default-constructed `font_family`), has no payload. Its
identity is 0, `is_tofu()` is true, every character is glyph 0 one em wide, and its em of 1000 units rises 800 above
the baseline and 200 below it. The asset system hands it out while a font loads or after it failed, and layout sets
missing-glyph boxes with it.

> [!WARNING]
> The strings of a `font_licence_record` view the family's payload. Keep the family, or a copy of it, while you read
> them.

## Laying out one line

`layout()` reads the text one code point at a time: each code point is one glyph, `glyph_for()` of the style's
family. Between neighbours it adds `kerning(previous, glyph)`, then the glyph's advance. Pen positions are summed in
font units as integers and scaled once per glyph, `units * sizePx / units_per_em()` in `f64`, so a long run collects no
rounding and three ems at 16 px end at 48 px exactly.

- A character the family does not map is glyph 0 at glyph 0's advance; the UI's labels draw glyph 0 as the tofu
  box without asking the glyph pool.
- `cluster` is the byte offset of the glyph's character in `text`, so a caret or a selection maps back to the string.
- With `maxWidthPx` above 0, the first glyph whose advance would end more than 1/64 px past it stops the run, and
  `metrics.truncated` is true. The slack is there because a box's width is itself a rounded sum, which can come out a
  hair below the text it was made for. This build neither wraps nor adds an ellipsis.
- `maxWidthPx` 0 means no limit, not no room. A caller whose box is 0 pixels wide or less lays nothing out rather
  than asking for 0, as a UI label that is not `FIT` does.
- `metrics.size.x` ends at the last glyph's advance, `size.y` is `metrics_at(sizePx).lineHeight`, `baseline` is the
  ascender, and an empty run is one empty line.

The run is refused with `INVALID_ARGUMENT` when the text is not UTF-8, when `sizePx` is not finite or lies outside
1 to 4096 pixels, or when `maxWidthPx` is not a finite width of 0 or more.

```cpp
#include "conjure/text/text_layout.h"

#include <vector>

using namespace conjure;
using namespace conjure::text;

// The glyph ids and pen positions of a run, copied out before the cache's next call reuses them.
core::result<std::vector<positioned_glyph>> glyphs_of(layout_cache &cache, const layout_request &request) {
    CONJURE_TRY_ASSIGN(const laid_out_text laid, layout(cache, request));
    return std::vector<positioned_glyph>(laid.glyphs.begin(), laid.glyphs.end());
}
```

> [!WARNING]
> A `laid_out_text` lives in the cache: its `glyphs` stay valid only until the next `layout()` or `measure()` on that
> cache. Use the glyphs at once, as the UI's paint does, or copy them.

## The layout cache

A `layout_cache` keeps the runs laid out recently, keyed by the text, the family's identity, the size and the width
limit. It has a fixed number of entries, `DEFAULT_LAYOUT_CACHE_ENTRIES` (1024) unless the constructor names another
(0 is raised to 1; `capacity()` says how many), found through a hash index and kept in a recency list:

- a hit moves the run to the front and allocates nothing;
- a miss takes an unused entry, or else the run used least recently, and lays the new run out into it;
- an entry keeps its text and glyph storage when it is reused, so an eviction by a run no longer than the longest the
  entry has held allocates nothing either.

`layout()` and `measure()` fill the same entry, so measuring a label and then drawing it lays it out once. The free
functions `layout(cache, request)` and `measure(cache, request)` are the forms the UI code calls; they forward to the
cache.

`clear()` forgets every run (after a font reload, for one). It is not needed for correctness: a reloaded family has a
new identity, so its runs miss and the old ones age out.

> [!WARNING]
> A layout cache is main-thread only. A moved-from cache may only be assigned to or destroyed.
<!-- doc-content:body:end -->

## Functions

<!-- doc-content:functions:start -->
<a id="api-summary"></a>

| Signature (short) | Purpose |
|---|---|
| `static font_family font_family::create_fallback()` | the tofu family |
| `bool font_family::is_tofu() const`, `u64 identity() const` | the tofu test and the payload's identity |
| `line_metrics font_family::metrics_at(f32 sizePx) const` | ascender, descender and line height at a size |
| `u16 glyph_for(char32_t) const`, `u16 advance(u16) const`, `i16 kerning(u16, u16) const`, `u16 units_per_em() const` | the cooked character map, advances and kerning |
| `span<const byte> font_family::font_program() const` | the face for the rasteriser; empty for tofu |
| `font_licence_record font_family::licence() const` | the licence record |
| `explicit layout_cache(u32 entryCapacity = DEFAULT_LAYOUT_CACHE_ENTRIES)` | a cache of that many runs |
| `result<laid_out_text> layout_cache::layout(const layout_request &)` | glyphs and box |
| `result<text_metrics> layout_cache::measure(const layout_request &)` | the box alone |
| `u32 layout_cache::capacity() const`, `void clear()` | the entry count; forget every run |
| `result<laid_out_text> layout(layout_cache &, const layout_request &)` | the free form of `layout_cache::layout` |
| `result<text_metrics> measure(layout_cache &, const layout_request &)` | the free form of `layout_cache::measure` |
<!-- doc-content:functions:end -->

------------------------------------------

**See also:**

<!-- doc-content:related:start -->
- C++ guide: [Fonts and import](fonts-and-import.md), [The glyph pool](glyph-pool.md)
- 🛠 Handbook: [Text module](../../text.md), [UI module](../../ui.md)
<!-- doc-content:related:end -->
