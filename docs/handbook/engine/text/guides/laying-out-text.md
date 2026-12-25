[Engine](../../../engine.md) → [Text](../../text.md) → [Text](index.md)

# Laying out text
<!-- doc-template:guide -->

|---|---|
| Name | Laying out text |
| Module | Text |
| `#include` | `conjure/text/text_layout.h` |
| Overview | [Text](../../text.md) |

<!-- doc-content:purpose:start -->
Layout turns a run of UTF-8 text into lines of glyphs with pen positions, and gives its box.
`conjure/text/text_layout.h` holds the `font_family` a font document cooks to and the layout: one style, kerned, left to
right, each character drawn with the first font of the family's fallback chain that has it, in lines that wrap at a
width and are cut, ended with an ellipsis or set smaller when they do not fit. Both `layout()` and `measure()` read a
`layout_cache` of fixed size, so a steady frame allocates nothing. Everything is in `namespace conjure::text`;
[Fonts and import](fonts-and-import.md) covers where a family comes from.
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
| Limit the lines' width | `layout_request::unbounded` to false and `wrapWidth`; `wrap` breaks longer lines |
| Limit the number of lines | `layout_request::maxLines` |
| Say what becomes of text that does not fit | `layout_request::overflow`; `text_metrics::truncated` says text was left out |
| Get the font a glyph is drawn with | `layout_cache::family_at(family, glyph.family)` and `glyph.face` |
| Give every font a last fallback | `layout_cache::set_global_fallback(family)` |
| Know whether characters had no font | `layout_cache::missing_characters()` |
| Draw something while a font loads | nothing: the font type's fallback is the tofu family, which lays out boxes |
| Know a family's line height at a size | `font_family::metrics_at(sizePx)` |
| Tell two loads of a font apart | `font_family::identity()` |
| Forget every cached run | `layout_cache::clear()` |
<!-- doc-content:at_a_glance:end -->

## Variables and Properties

<!-- doc-content:variables:start -->
| Type | Fields |
|---|---|
| `text_style` | `family` (a `font_family`, the tofu family by default), `sizePx` (the em in pixels, 16 by default) and `face` (a `font_face_style`, `REGULAR` by default) |
| `layout_request` | `text` (UTF-8, as the UI store holds it), `style`, and the limits below |
| `positioned_glyph` | `glyph` (the glyph id), `penX` (pixels from its line's start, kerning applied), `cluster` (the byte offset of the character it came from), `family` (whose glyph it is, for `family_at()`; 0 is the run's own) and `face` |
| `text_line` | `firstGlyph` and `glyphCount` (its glyphs), `width` (to the last advance) and `baseline` (from the run's top) |
| `text_metrics` | `size` (the widest line, and a line's height for each line), `baseline` (the first line's, from the top), `lineCount` (1 for an empty text), `appliedScale` (what `SHRINK` set the text at) and `truncated` |
| `laid_out_text` | `glyphs` in line order and `lines`, spans the cache owns, and `metrics` |
| `line_metrics` | `ascender` above the baseline, `descender` below it (negative) and `lineHeight`, the distance from one baseline to the next, all in pixels |

| Limit of `layout_request` | Default | Meaning |
|---|---|---|
| `unbounded` | `true` | nothing limits a line's width |
| `wrapWidth` | 0 | the widest a line may be, in pixels, without `unbounded`; 0 is no room at all, so no glyph fits |
| `wrap` | `true` | a longer line goes on in the next one; needs a width |
| `overflow` | `CLIP` | what happens to text that does not fit ([Text that does not fit](#text-that-does-not-fit)) |
| `maxLines` | 0 | the most lines; 0 for any number |
| `minScale` | 0.75 | the least part of the size `SHRINK` sets the text at, above 0 and up to 1 |

Later versions add tracking and features to `text_style`.
<!-- doc-content:variables:end -->

<!-- doc-content:body:start -->
## The font family

A `font_family` is the loaded form of a font document (asset type `"conjure.text.font"`). It is read-only and
shared: copies share one payload, so passing a family by value costs a reference count. `font_ref` is the
`assets::asset_ref<font_family>` that components and scripts hold.

| Accessor | Gives |
|---|---|
| `has_face(style)`, `face_of(style)` | whether the family has a face of its own for a style, and the face its text draws with: that one, else the regular face. There is no synthetic bold or italic |
| `glyph_for(character, style)` | the glyph of a character; 0, the missing glyph, for one the face lacks. A DYNAMIC family has every character of its files, a baked one those its import baked |
| `advance(glyph, style)`, `kerning(left, right, style)` | font units; `units_per_em(style)` scales them to pixels, and the faces of one family may have different ems |
| `metrics_at(sizePx)` | `line_metrics` at a size, the regular face's for every style: its ascender and descender scaled by `sizePx / units_per_em()`, and their distance plus its line gap |
| `chain_size()`, `chain_family(index)`, `find_in_chain(character, style)` | the fallback chain ([Fallback fonts](#fallback-fonts)) |
| `document()` | the font document's asset id; nil for the tofu family |
| `mode()`, `hinting()`, `subpixel_below_px()` | the document's render settings |
| `font_program(style)` | a face's TrueType or OpenType bytes, for the rasteriser; empty for a baked family |
| `prewarm_characters()`, `prewarm_sizes()` | what [the glyph pool](glyph-pool.md#rasterising-ahead) may rasterise ahead |
| `licence()` | a `font_licence_record`: the type, the copyright line, the notice, and the texts of the licence file and the NOTICE file |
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

Glyph ids belong to a face, so pass the style you asked `glyph_for()` with to `advance()` and `kerning()` too.

## Fallback fonts

A font document's `fallback` list names other font documents. The loader flattens the lists into the family's
**chain**: the family itself, then each fallback followed by its own chain, each document once at its first place. A
fallback that failed to load is left out. The font type reloads with its dependencies, so when a fallback changes, the
families that list it load again and get new identities. Fonts that list each other form a cycle: each of them fails to
load with `CYCLIC_DEPENDENCY`, and its text draws as tofu.

`find_in_chain(character, style)` gives the first family of the chain whose face for the style has the character, as a
`font_chain_glyph`: the family's place in the chain, the glyph and the face. A family without a face for the style looks
in its regular one.

`layout_cache::set_global_fallback(family)` adds one more family after every chain. The game UI sets it through
`ui_runtime::set_global_font_fallback()`
([Running the game UI](../../ui/guides/running-game-ui.md#providers)). Another family forgets every cached run, so the
caller measures its text again. Text of the tofu family itself stays tofu.

A character nothing has is glyph 0 of the run's own family. It takes that glyph's advance, and the game UI draws the
missing-glyph box in it. `missing_characters()` counts them over every run laid out; a run found in the cache counts no
more. Outside a Distribution build the log names each one once for a family, at most 256 for a cache:

```text
TEXT_CHARACTER_MISSING: neither font Pixel Hero nor its fallbacks have U+20AC (€), so it draws as the missing-character box; add a font that has it to the font document's 'fallback' list
```

## Lines

`layout()` reads the text one code point at a time, and each code point is one glyph. Between two glyphs of the same
family and face it adds their kerning, then the glyph's advance. Pen positions are summed in font units as integers and
scaled once per glyph, `units * sizePx / units_per_em()` in `f64`, so a long line collects no rounding and three ems at
16 px end at 48 px exactly. A stretch of another face has its own em, so it counts again from where the last one ended.

Every `\n`, `\r\n` and `\r` ends a line and has no glyph. With a width and `wrap`, a line that is too long also breaks,
at the last of these places that fits:

- after a space, a tab or another breaking space, never at a no-break space. Spaces that no longer fit before the break
  get no glyph and push nothing to the next line, and a line's `width` leaves out the spaces it was wrapped after;
- after a hyphen inside a word, but not before a digit;
- beside a CJK character, but not before closing punctuation or small kana, and not after opening punctuation;
- inside a word, when the word alone is wider than a line.

Every line starts at 0; aligning the lines is the caller's work. The heights and baselines are those of the run's own
family, whichever fonts draw the line, so a fallback character never moves the lines.

A line may end 1/64 px past `wrapWidth`. A box's width is itself a rounded sum, which can come out a hair below the
text it was made for.

## Text that does not fit

A line that may not break, and the last line `maxLines` allows, can hold more text than its width. `overflow` decides:

| `overflow_mode` | What happens |
|---|---|
| `CLIP` | the line is cut after the last glyph that fits |
| `ELLIPSIS` | it is cut and ends with an ellipsis: U+2026 of the run's own family, or three full stops when that family has none. The line stays cut without one when there is no room for it |
| `SHRINK` | with a width, the whole run is set at the largest size, in quarter pixels, at which all of it fits and no word is broken, down to `minScale` of the style's size. If it does not fit there either, it is cut at that size |

`truncated` is true when text with ink was left out. Draw at `sizePx * appliedScale`; the pen positions and baselines
are at that size already.

The run is refused with `INVALID_ARGUMENT` when the text is not UTF-8, when `sizePx` is not finite or lies outside 1 to
4096 pixels, when `wrapWidth` is negative or not finite, or is not 0 beside `unbounded`, and when `minScale` is not
above 0 and at most 1.

```cpp
#include "conjure/text/text_layout.h"

#include <vector>

using namespace conjure;
using namespace conjure::text;

// A glyph with what drawing it takes, copied out before the cache's next call reuses the run.
struct placed_glyph {
    font_family family = {};
    font_face_style face = font_face_style::REGULAR;
    u16 glyph = 0;
    math::vec2 pen = math::vec2(0.0f);      // from the run's top left, y down to the baseline
};

// A text in a box: lines wrapped at its width, three at most, the last one ending with an ellipsis.
core::result<std::vector<placed_glyph>> glyphs_in_box(
  layout_cache &cache,
  const text_style &style,
  std::string_view text,
  f32 widthPx
) {
    const layout_request request = {
      .text = text,
      .style = style,
      .unbounded = false,
      .wrapWidth = widthPx,
      .overflow = overflow_mode::ELLIPSIS,
      .maxLines = 3,
    };
    CONJURE_TRY_ASSIGN(const laid_out_text laid, layout(cache, request));
    std::vector<placed_glyph> placed = {};
    for (const text_line &line : laid.lines) {
        for (const positioned_glyph &glyph : laid.glyphs.subspan(line.firstGlyph, line.glyphCount)) {
            placed.push_back({
              .family = cache.family_at(style.family, glyph.family),
              .face = glyph.face,
              .glyph = glyph.glyph,
              .pen = math::vec2(glyph.penX, line.baseline),
            });
        }
    }
    return placed;
}
```

> [!WARNING]
> A `laid_out_text` lives in the cache: its `glyphs` and `lines` stay valid only until the next `layout()` or
> `measure()` on that cache. Use them at once, as the UI's paint does, or copy them.

## The layout cache

A `layout_cache` keeps the runs laid out recently, keyed by the text, the family's identity, the size, the face and the
limits. A limit that has no effect, such as `wrap` without a width, is not part of the key, so measuring a label and
painting it find the same run. The cache has a fixed number of entries, `DEFAULT_LAYOUT_CACHE_ENTRIES` (1024) unless the
constructor names another (0 is raised to 1; `capacity()` says how many), found through a hash index and kept in a
recency list:

- a hit moves the run to the front and allocates nothing;
- a miss takes an unused entry, or else the run used least recently, and lays the new run out into it;
- an entry keeps its text and glyph storage when it is reused, so an eviction by a run no longer than the longest the
  entry has held allocates nothing either.

`layout()` and `measure()` fill the same entry, so measuring a label and then drawing it lays it out once. The free
functions `layout(cache, request)` and `measure(cache, request)` are the forms the UI code calls; they forward to the
cache.

`clear()` forgets every run (after a font reload, for one). It is not needed for correctness: a reloaded family has a
new identity, so its runs miss and the old ones age out. So does a family whose fallback reloaded.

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
| `u16 glyph_for(char32_t, font_face_style) const`, `u16 advance(u16, font_face_style) const`, `i16 kerning(u16, u16, font_face_style) const`, `u16 units_per_em(font_face_style) const` | a face's cooked character map, advances and kerning; the style is `REGULAR` when left out |
| `bool has_face(font_face_style) const`, `font_face_style face_of(font_face_style) const` | the family's own faces, and the one text of a style draws with |
| `usize chain_size() const`, `const font_family &chain_family(usize) const`, `font_chain_glyph find_in_chain(char32_t, font_face_style) const` | the fallback chain, this family first |
| `span<const byte> font_family::font_program(font_face_style) const` | a face for the rasteriser; empty for tofu and for a baked family |
| `font_licence_record font_family::licence() const` | the licence record |
| `explicit layout_cache(u32 entryCapacity = DEFAULT_LAYOUT_CACHE_ENTRIES)` | a cache of that many runs |
| `result<laid_out_text> layout_cache::layout(const layout_request &)` | glyphs, lines and box |
| `result<text_metrics> layout_cache::measure(const layout_request &)` | the box alone |
| `u32 layout_cache::capacity() const`, `void clear()` | the entry count; forget every run |
| `void layout_cache::set_global_fallback(const font_family &)` | the family that ends every chain; the tofu family for none |
| `const font_family &layout_cache::family_at(const font_family &, u16) const` | the family `positioned_glyph::family` names |
| `u64 layout_cache::missing_characters() const` | the characters no family had |
| `result<laid_out_text> layout(layout_cache &, const layout_request &)` | the free form of `layout_cache::layout` |
| `result<text_metrics> measure(layout_cache &, const layout_request &)` | the free form of `layout_cache::measure` |
<!-- doc-content:functions:end -->

------------------------------------------

**See also:**

<!-- doc-content:related:start -->
- C++ guide: [Fonts and import](fonts-and-import.md), [The glyph pool](glyph-pool.md)
- 🛠 Handbook: [Text module](../../text.md), [UI module](../../ui.md)
<!-- doc-content:related:end -->
