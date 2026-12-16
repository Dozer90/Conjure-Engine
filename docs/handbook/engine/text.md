---
kind: module
---

[Engine](../engine.md)

# Text
<!-- doc-template:module -->

|---|---|
| Type | Module |
| Namespace | `conjure::text` |
| Include Folder Path | `engine/include/conjure/text` |
| Source Folder Path | `engine/src/text` |

<!-- doc-content:purpose:start -->
`conjure::text` (target `conjure_text`, alias `conjure::text`) is the engine's font and text module. Today it reads
font files: a bounds-checked big-endian reader, an OpenType (sfnt) font that owns its bytes and maps characters to
glyphs exactly as ImGui's rasteriser (stb_truetype) does, and the check a font file must pass before a rasteriser
reads it. The editor widget kit's font loader, typography and code ligatures read fonts through it. It links no
FreeType and no ImGui, is part of `conjure_shared` and ships in every build, Distribution included. It has no glyph
rasteriser, font asset, layout or line breaking yet.

This chapter is for people changing the font readers or building text features on them. See
`engine/src/text/README.md` for additional implementation notes.
<!-- doc-content:purpose:end -->

## Dependency Graph

![Text module dependencies](../../assets/diagrams/engine-text-dependencies.svg)

## Headers

| File | Description | Provides |
|---|---|---|
| [byte_reader.h](text/byte-reader.md) | Big-endian reads from font data (moved from the editor kit&#x27;s text code). |  |
| [font_check.h](text/font-check.md) | The check a font file passes before a rasteriser reads it (moved from the editor kit&#x27;s font loader). | [`character_range`](text/font-check/character-range.md) |
| [font_document.h](text/font-document.md) | A font document as parsed: the members it holds, in its current format version. | [`code_point_range`](text/font-document/code-point-range.md)<br>[`font_atlas`](text/font-document/font-atlas.md)<br>[`font_diagnostic`](text/font-document/font-diagnostic.md)<br>[`font_document`](text/font-document/font-document.md)<br>[`font_dynamic_settings`](text/font-document/font-dynamic-settings.md)<br>[`font_faces`](text/font-document/font-faces.md)<br>[`font_glyphs`](text/font-document/font-glyphs.md)<br>[`font_licence`](text/font-document/font-licence.md)<br>[`font_raster_settings`](text/font-document/font-raster-settings.md)<br>[`font_raster_sizes`](text/font-document/font-raster-sizes.md)<br>[`font_render_settings`](text/font-document/font-render-settings.md)<br>[`font_sdf_settings`](text/font-document/font-sdf-settings.md) |
| [glyph_pool.h](text/glyph-pool.md) | The <code>DYNAMIC</code> glyph pool. | [`glyph_key`](text/glyph-pool/glyph-key.md)<br>[`glyph_lookup`](text/glyph-pool/glyph-lookup.md)<br>[`glyph_placement`](text/glyph-pool/glyph-placement.md)<br>[`glyph_pool`](text/glyph-pool/glyph-pool.md)<br>[`glyph_pool_desc`](text/glyph-pool/glyph-pool-desc.md)<br>[`glyph_pool_stats`](text/glyph-pool/glyph-pool-stats.md) |
| [log_category.h](text/log-category.md) | Declarations for <code><a href="core/log/log-category.html">log_category</a>.h</code>. |  |
| [opentype_font.h](text/opentype-font.md) | A parsed font that owns its bytes. | [`face_metrics`](text/opentype-font/face-metrics.md)<br>[`font_table`](text/opentype-font/font-table.md)<br>[`glyph_kerning`](text/opentype-font/glyph-kerning.md)<br>[`opentype_font`](text/opentype-font/opentype-font.md) |
| [register.h](text/register.md) | What the text module registers with the asset system. |  |
| [text_layout.h](text/text-layout.md) | The font family a font document cooks to, and this build&#x27;s text layout: one line, one style, kerned, no fallback chain and no wrapping. | [`font_family`](text/text-layout/font-family.md)<br>[`font_licence_record`](text/text-layout/font-licence-record.md)<br>[`laid_out_text`](text/text-layout/laid-out-text.md)<br>[`layout_cache`](text/text-layout/layout-cache.md)<br>[`layout_cache::entry`](text/text-layout/layout-cache-entry.md)<br>[`layout_request`](text/text-layout/layout-request.md)<br>[`line_metrics`](text/text-layout/line-metrics.md)<br>[`positioned_glyph`](text/text-layout/positioned-glyph.md)<br>[`text_metrics`](text/text-layout/text-metrics.md)<br>[`text_style`](text/text-layout/text-style.md) |

## Breakdown

<!-- doc-content:breakdown:start -->
### Shape of the module

`engine/src/text/CMakeLists.txt` declares `conjure_add_module(text ... PUBLIC_DEPS conjure::core conjure::assets)`
with no `CONJURE_WITH_*` option, so the module is in every build. `engine/CMakeLists.txt` lists it after `assets`
and before `ui` in `CONJURE_ENGINE_MODULES`. No source of the module uses `conjure::assets` yet.

| Header (`conjure/text/`) | Contents | Source |
|---|---|---|
| `byte_reader.h` | `in_range`, `read_u8`, `read_u16`, `read_i16`, `read_u32`, `opentype_tag` | header-only |
| `opentype_font.h` | `opentype_font`, `face_metrics`, `font_table`, `read_face_metrics`, `format4_glyph`, `format12_glyph`, `NO_GLYPH`, `MIN_UNITS_PER_EM`, `MAX_UNITS_PER_EM` | `opentype_font.cpp` |
| `font_check.h` | `check_font_data`, `character_range` | `font_check.cpp` |
| `log_category.h` | `LOG_TEXT`, the category `"text"` | `log_category.cpp` |

Two libraries depend on it: `conjure::ui` (publicly) and the editor widget kit, `conjure_editor_kit` (publicly).
The kit's font loader runs [`check_font_data`](text/font-check.md#function-check-font-data) over the characters it
bakes into every type role, its typography reads each face's metrics with
[`read_face_metrics`](text/opentype-font.md#function-read-face-metrics) and parses the monospace face into an
[`opentype_font`](text/opentype-font/opentype-font.md), and its code ligatures and glyph-substitution reader walk
the font's tables with the byte reader.

### Reading font data

Every number in an OpenType file is big-endian, and every offset in it is data a damaged or hostile file controls.
The [byte reader](text/byte-reader.md) therefore never reads past its span: `read_u8`, `read_u16`, `read_i16` and
`read_u32` return 0 for a read that would leave the data, and `in_range(data, offset, count)` answers, without
overflowing, whether a structure fits for a caller that must know. `opentype_tag("GSUB")` gives a four-character
tag as the `u32` a font stores, as a `constexpr`.

### The OpenType font

[`opentype_font::parse(bytes)`](text/opentype-font/opentype-font.md#function-parse) takes the font's bytes by
value and keeps them; the font is movable, not copyable, and read-only afterwards. It refuses with
`core::error_code::INVALID_ARGUMENT` and a sentence saying what is wrong when:

- the data is shorter than the sfnt header, is a collection (`ttcf`), or is not TrueType (`0x00010000` or `true`)
  or OpenType with CFF outlines (`OTTO`);
- the table directory, or any table it lists, lies outside the data;
- `head` or `hhea` is missing or short, the em (`head.unitsPerEm`) lies outside `MIN_UNITS_PER_EM` to
  `MAX_UNITS_PER_EM` (16 to 16384, the range OpenType allows: a smaller em would make one font unit many pixels),
  or the line height (`hhea` ascender minus descender) is not positive;
- `maxp` is missing or short, or gives no glyphs;
- `hmtx` is missing, `hhea` gives no long metrics (`numberOfHMetrics` 0), or `hmtx` is shorter than those long
  metrics plus a short one for every other glyph;
- `cmap` is missing, cut short, has no Unicode record, or its selected subtable is not format 4 or 12 or does not
  fit.

The parsed font answers `data()`, `glyph_count()`, `metrics()` (a `face_metrics` of the em, ascender and
descender), `table(tag)` (the bytes of the first directory record naming the tag, empty when there is none),
`glyph_for(character)` and `advance(glyph)` (the `hmtx` advance in font units; glyphs past the long metrics share the
last long advance, and a glyph the font does not have is 0). `face_metrics::line_ratio()` is
`(ascender - descender) / unitsPerEm`: a font baked at ImGui size S is S pixels from ascender to descender, so an em
of E pixels needs `S = E * line_ratio()`. `read_face_metrics(data)` reads the same metrics from raw bytes, without
parsing the rest.

The character map is the subtable stb_truetype selects: the last Unicode record of the `cmap` table (Microsoft
Unicode BMP or full repertoire, or any Unicode-platform record). A character's glyph is computed the way
stb_truetype computes it, even where stb_truetype departs from the OpenType specification, so `glyph_for` gives the
glyph ImGui draws:

- [`format4_glyph`](text/opentype-font.md#function-format4-glyph) runs stb_truetype's binary search, driven by the
  subtable's `searchRange`, `entrySelector` and `rangeShift` whatever their values, takes the segment it lands on,
  and returns a glyph read from `glyphIdArray` as it is, without the `idDelta` the specification adds. It returns
  false when a read would leave the table.
- [`format12_glyph`](text/opentype-font.md#function-format12-glyph) binary-searches the groups whatever their order
  and computes the glyph in 32 bits; the caller has checked that the groups fit.

`glyph_for` returns 0 (`.notdef`) for an unmapped character, a glyph id at or past the glyph count, or a lookup
that would leave the map. `NO_GLYPH` (`0xFFFF`) is an id no font has, since glyph counts stop at 65535; the kit maps
characters outside its baked ranges to it so that no substitution rule ever matches them.

### The font check

ImGui's rasteriser asserts on data it cannot read and reads offsets without checking them, so a file is checked
before it ever reaches one. [`check_font_data(data, characters)`](text/font-check.md#function-check-font-data)
reads the tables as stb_truetype finds them (the first directory record naming a tag; a record at offset 0 is a
missing table) and returns `INVALID_ARGUMENT` with a sentence when:

- the data is not a single TrueType or OpenType font, or its directory or a table lies outside it;
- `cmap`, `head`, `hhea`, `hmtx` or `maxp` is missing;
- there is no `glyf` table: CFF outlines are refused (stb_truetype walks CFF data in a buffer it sizes at 512 MiB
  instead of the table), and so is a font without outlines; a missing `loca` is refused as well;
- `head` is short or lacks its magic number, the em is outside 16 to 16384, `maxp` is short or gives no glyphs,
  `hhea` is short or its ascender equals its descender, or `hmtx` is shorter than the glyph count needs;
- `head` names a glyph location format other than 0 or 1, `loca` is shorter than the glyph count needs, a `loca`
  entry points outside `glyf` or backwards, or a glyph that is not empty is shorter than its 10-byte header (the
  glyph box stb_truetype reads for any glyph it measures);
- the character map is cut short, has no Unicode record, or its selected subtable is not format 4 or 12 or has no
  segments;
- for some character of `characters`, a character-map read would leave the map or the glyph id is not below the
  glyph count (stb_truetype indexes the glyph locations and metrics with it unchecked);
- no printable ASCII character (U+0020 to U+007E) among `characters` maps to a glyph other than 0.

The check shares `format4_glyph` and `format12_glyph` with the reader, so it vouches for exactly the glyphs the
rasteriser will be handed. It does not read outlines (contours, points, composite components), so it cannot vouch for
rasterising every glyph of a file that passes. It reads the caller's bytes in place and allocates nothing unless it
refuses, when it formats the message.

The following helper checks a font for printable ASCII and keeps it:

```cpp
#include "conjure/text/font_check.h"
#include "conjure/text/opentype_font.h"

#include "conjure/core/result.h"

#include <array>
#include <cstddef>
#include <utility>
#include <vector>

conjure::core::result<conjure::text::opentype_font> read_checked_font(std::vector<std::byte> bytes) {
    constexpr std::array<conjure::text::character_range, 1> ASCII = {{{0x20, 0x7E}}};
    CONJURE_TRY(conjure::text::check_font_data(bytes, ASCII));
    return conjure::text::opentype_font::parse(std::move(bytes));
}
```

> [!CAUTION]
> `opentype_font::parse` alone does not make a font safe for stb_truetype: it accepts CFF fonts and reads no glyph
> locations, and stb_truetype reads unchecked offsets. Run `check_font_data` over the characters a rasteriser will
> bake before handing it the bytes.

### Related

- README: `engine/src/text/README.md`
- C++ guide: [Text](text/guides/index.md)
- 🛠 Handbook: [UI module](ui.md), [Editor Architecture](../editor/editor.md)
<!-- doc-content:breakdown:end -->

## Threading Model

<!-- doc-content:threading:start -->
The module keeps no shared state. The byte reader, `read_face_metrics`, `format4_glyph`, `format12_glyph` and
`check_font_data` are free functions over the caller's bytes, so any thread may call them on data it owns or that
nothing writes meanwhile. An `opentype_font` is read-only after `parse()`: its const members may be called from any
number of threads at once, but it must not be moved while another thread reads it. `LOG_TEXT` may be logged under
from any thread.
<!-- doc-content:threading:end -->

## Extension Points

<!-- doc-content:extensions:start -->
The module has no registry or callback to extend. Code that needs another table reads it through
`opentype_font::table(tag)` and the byte reader, as the editor kit's glyph-substitution reader does for `GSUB`; a
reader that hands its glyphs to stb_truetype must compute them with `format4_glyph` and `format12_glyph`, so that it
agrees with the rasteriser and with the font check.
<!-- doc-content:extensions:end -->

## Testing

<!-- doc-content:testing:start -->
`tests/text/` builds `conjure_text_tests`, one `test_<header>.cpp` per public header, and `conjure_header_check`
compiles every public header on its own. No case needs a downloaded font: the fonts are built by hand by
`conjure/testing/truetype_builder.h` (`make_ligature_font` and its options), in `conjure_test_support`.

| File | Covers |
|---|---|
| `test_byte_reader.cpp` | reads give 0 outside the data, every read at the last bytes and one past them |
| `test_opentype_font.cpp` | the parsed test font (glyphs, metrics, advances, character map); each refusal, a character map or advances cut short to the byte; `read_face_metrics` and the 16 to 16384 em range; format 4 mapped as stb_truetype maps it (an entry taken without its `idDelta`, zero search fields, a lookup that would leave the map); moves |
| `test_font_check.cpp` | the hand-built fonts accepted for the characters they map, the named characters deciding which glyphs are computed, each refusal, and a passing check that allocates nothing (`conjure/testing/allocation_scope.h`) |
| `test_log_category.cpp` | `LOG_TEXT` registered as `text` and reaching the sinks under that name |

The allocation case is the module's entry in `tools/portability/memory_budgets.json`. The editor kit's own font
cases, for the characters it bakes, stay in the editor tests (`test_font_loader.cpp`).

```
python tools/build.py --target conjure_text_tests
ctest --test-dir <build dir> -R "^text\."
```
<!-- doc-content:testing:end -->
