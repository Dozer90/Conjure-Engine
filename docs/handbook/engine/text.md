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
`conjure::text` (target `conjure_text`, alias `conjure::text`) is the engine's font and text module. It reads font
files: a bounds-checked big-endian reader, an OpenType (sfnt) font that owns its bytes, maps characters to glyphs and
reads kerning, and the check a font file must pass before a rasteriser reads it. On top of them it holds text for the
game UI: the font document and its importers, the cooked font family with its fallback chain, kerned layout in lines
with a fixed-size cache, the DYNAMIC glyph pool, and the pages a RASTER or SDF family is baked into at import. Glyphs
are rasterised by FreeType inside `conjure_freetype`, a runtime component the engine loads at startup. The module itself
links no FreeType and no ImGui, is part of `conjure_shared` and ships in every build, Distribution included.

This chapter is for people changing the font readers, the font pipeline or the glyph pool, or building text features
on them. The [C++ guides](text/guides/index.md) cover each part in depth; see `engine/src/text/README.md` for
additional implementation notes.
<!-- doc-content:purpose:end -->

## Dependency Graph

![Text module dependencies](../../assets/diagrams/engine-text-dependencies.svg)

## Headers

| File | Description | Provides |
|---|---|---|
| [byte_reader.h](text/byte-reader.md) | Big-endian reads from font data (moved from the editor kit&#x27;s text code). |  |
| [font_check.h](text/font-check.md) | The check a font file passes before a rasteriser reads it (moved from the editor kit&#x27;s font loader). | [`character_range`](text/font-check/character-range.md) |
| [font_document.h](text/font-document.md) | A font document as parsed: the members it holds, in its current format version. | [`code_point_range`](text/font-document/code-point-range.md)<br>[`font_atlas`](text/font-document/font-atlas.md)<br>[`font_diagnostic`](text/font-document/font-diagnostic.md)<br>[`font_document`](text/font-document/font-document.md)<br>[`font_dynamic_settings`](text/font-document/font-dynamic-settings.md)<br>[`font_faces`](text/font-document/font-faces.md)<br>[`font_glyph_list`](text/font-document/font-glyph-list.md)<br>[`font_glyphs`](text/font-document/font-glyphs.md)<br>[`font_licence`](text/font-document/font-licence.md)<br>[`font_origin`](text/font-document/font-origin.md)<br>[`font_origin_file`](text/font-document/font-origin-file.md)<br>[`font_raster_settings`](text/font-document/font-raster-settings.md)<br>[`font_raster_sizes`](text/font-document/font-raster-sizes.md)<br>[`font_render_settings`](text/font-document/font-render-settings.md)<br>[`font_sdf_settings`](text/font-document/font-sdf-settings.md) |
| [glyph_atlas.h](text/glyph-atlas.md) | The baked pages of a font family. | [`glyph_atlas`](text/glyph-atlas/glyph-atlas.md)<br>[`glyph_atlas_size`](text/glyph-atlas/glyph-atlas-size.md) |
| [glyph_pool.h](text/glyph-pool.md) | The <code>DYNAMIC</code> glyph pool. | [`glyph_key`](text/glyph-pool/glyph-key.md)<br>[`glyph_lookup`](text/glyph-pool/glyph-lookup.md)<br>[`glyph_placement`](text/glyph-pool/glyph-placement.md)<br>[`glyph_pool`](text/glyph-pool/glyph-pool.md)<br>[`glyph_pool_desc`](text/glyph-pool/glyph-pool-desc.md)<br>[`glyph_pool_stats`](text/glyph-pool/glyph-pool-stats.md) |
| [log_category.h](text/log-category.md) | Declarations for <code><a href="core/log/log-category.html">log_category</a>.h</code>. |  |
| [opentype_font.h](text/opentype-font.md) | A parsed font that owns its bytes. | [`face_metrics`](text/opentype-font/face-metrics.md)<br>[`font_table`](text/opentype-font/font-table.md)<br>[`glyph_kerning`](text/opentype-font/glyph-kerning.md)<br>[`opentype_font`](text/opentype-font/opentype-font.md) |
| [register.h](text/register.md) | What the text module registers with the asset system. |  |
| [text_layout.h](text/text-layout.md) | The font family a font document cooks to, and this build&#x27;s text layout: one style, kerned, left to right, each character from the first family of the chain that has it, in lines that wrap at a width, and cut, ended with an ellipsis or shrunk when they do not fit. | [`font_chain_glyph`](text/text-layout/font-chain-glyph.md)<br>[`font_family`](text/text-layout/font-family.md)<br>[`font_licence_record`](text/text-layout/font-licence-record.md)<br>[`laid_out_text`](text/text-layout/laid-out-text.md)<br>[`layout_cache`](text/text-layout/layout-cache.md)<br>[`layout_cache::entry`](text/text-layout/layout-cache-entry.md)<br>[`layout_cache::line_end`](text/text-layout/layout-cache-line-end.md)<br>[`layout_cache::missing_character`](text/text-layout/layout-cache-missing-character.md)<br>[`layout_request`](text/text-layout/layout-request.md)<br>[`line_metrics`](text/text-layout/line-metrics.md)<br>[`positioned_glyph`](text/text-layout/positioned-glyph.md)<br>[`text_line`](text/text-layout/text-line.md)<br>[`text_metrics`](text/text-layout/text-metrics.md)<br>[`text_style`](text/text-layout/text-style.md) |

## Breakdown

<!-- doc-content:breakdown:start -->
### Shape of the module

`engine/src/text/CMakeLists.txt` declares `conjure_add_module(text ... PUBLIC_DEPS conjure::core conjure::assets)`
with no `CONJURE_WITH_*` option, so the module is in every build. `engine/CMakeLists.txt` lists it after `assets`
and before `ui` in `CONJURE_ENGINE_MODULES`. Two private dependencies: yyjson, which the font document's parser reads
directly because `core::json` keeps no source positions, and `conjure::thirdparty::engine_content`, which installs the
engine's own content (the engine font, Inter) as `<bin>/engine` beside every executable that links the module. The
module's CMake file also builds the `conjure_freetype` component from `engine/src/text/freetype/`; `conjure_text`
depends on it without linking it, so the component is built beside every such executable.

| Header (`conjure/text/`) | Contents | Source |
|---|---|---|
| `byte_reader.h` | `in_range`, `read_u8`, `read_u16`, `read_i16`, `read_u32`, `opentype_tag` | header-only |
| `opentype_font.h` | `opentype_font` (with kerning), `face_metrics`, `font_table`, `glyph_kerning`, `read_face_metrics`, `format4_glyph`, `format12_glyph`, `NO_GLYPH`, `MIN_UNITS_PER_EM`, `MAX_UNITS_PER_EM`, `MAX_KERNING_SUBTABLES`, `MAX_KERNING_READS`, `character_map_rule` | `opentype_font.cpp` |
| `font_check.h` | `check_font_data`, `character_range`, `font_outlines` | `font_check.cpp` |
| `font_document.h` | the font document's model, `parse_font_document`, `write_font_document`, `parse_font_glyph_list`, `font_diagnostic`, `font_error`, the glyph sets and licence types | `font_document.cpp` |
| `text_layout.h` | `font_family`, `font_ref`, `font_chain_glyph`, `text_style`, `layout_request`, `text_line`, `layout_cache`, `layout`, `measure` | `font_family.cpp`, `layout_cache.cpp` |
| `glyph_pool.h` | `glyph_pool`, `glyph_key`, `glyph_lookup`, `glyph_pool_desc`, `glyph_pool_stats` | `glyph_pool.cpp` |
| `glyph_atlas.h` | `glyph_atlas`, `glyph_atlas_size` | `glyph_atlas.cpp` |
| `register.h` | `register_asset_types`, the type and importer names, `FREETYPE_COMPONENT`, `install_freetype_component`, `uninstall_glyph_rasteriser` | `register.cpp`, `font_importer.cpp`, `font_file_importer.cpp`, `font_licence.cpp`, `glyph_rasteriser.cpp` |
| `log_category.h` | `LOG_TEXT`, the category `"text"` | `log_category.cpp` |

Four private headers sit beside the sources: `font_family_data.h` (the cooked payload and its codec),
`font_importers.h` (the three importers), `glyph_bake.h` (the bake of RASTER and SDF families) and `glyph_rasteriser.h`
(the rasteriser interface the pool and the bake draw through).
`freetype/freetype_component.h` is the component's C boundary.

Three libraries depend on the module. `conjure::ui` (publicly) lays its labels out and owns the glyph pool. The engine
(privately) registers the font asset types from its assets subsystem, loads `conjure_freetype` at startup, and its UI
subsystem uploads the pool's dirty pages and the baked fonts' pages to the renderer. The editor widget kit,
`conjure_editor_kit` (publicly), reads fonts through the reader: its font loader runs
[`check_font_data`](text/font-check.md#function-check-font-data) over the characters it bakes into every type role, its
typography reads each face's metrics with [`read_face_metrics`](text/opentype-font.md#function-read-face-metrics) and
parses the monospace face into an [`opentype_font`](text/opentype-font/opentype-font.md), and its code ligatures and
glyph-substitution reader walk the font's tables with the byte reader.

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

The font also reads **kerning**, the space a font adds or removes between two particular glyphs: `has_kerning()`,
`kerning(left, right)` and `kerning_pairs(glyphs)` read the GPOS `kern` feature's pair adjustments, or else the legacy
`kern` table. `parse()` checks every kerning structure it will read, so it also refuses a font whose `GPOS` or `kern`
data does not fit, or whose `kern` feature reaches more than `MAX_KERNING_SUBTABLES` subtables.
[Fonts and import](text/guides/fonts-and-import.md#kerning) gives the rules.

### The font check

ImGui's rasteriser asserts on data it cannot read and reads offsets without checking them, so a file is checked before
it ever reaches one. [`check_font_data(data, characters, outlines, rule)`](text/font-check.md#function-check-font-data)
reads the tables as stb_truetype finds them (the first directory record naming a tag; a record at offset 0 is a missing
table) and returns `INVALID_ARGUMENT` with a sentence when:

- the data is not a single TrueType or OpenType font, or its directory or a table lies outside it;
- `cmap`, `head`, `hhea`, `hmtx` or `maxp` is missing;
- it has no outlines the caller's rasteriser reads (below), or a missing `loca` beside `glyf`;
- `head` is short or lacks its magic number, the em is outside 16 to 16384, `maxp` is short or gives no glyphs,
  `hhea` is short or its ascender equals its descender, or `hmtx` is shorter than the glyph count needs;
- `head` names a glyph location format other than 0 or 1, `loca` is shorter than the glyph count needs, a `loca`
  entry points outside `glyf` or backwards, or a glyph that is not empty is shorter than its 10-byte header (the
  glyph box stb_truetype reads for any glyph it measures);
- a composite glyph contains itself, nests more than `MAX_COMPOSITE_DEPTH` (16) composite glyphs deep, expands to more
  than `MAX_COMPOSITE_COMPONENTS` (65,536) components, each counted as often as it is drawn, or has a component list
  that runs past its end;
- the character map is cut short, has no Unicode record, or its selected subtable is not format 4 or 12 or has no
  segments;
- for some character of `characters`, a character-map read would leave the map or the glyph id is not below the
  glyph count (stb_truetype indexes the glyph locations and metrics with it unchecked);
- no printable ASCII character (U+0020 to U+007E) among `characters` maps to a glyph other than 0.

Two arguments say who will draw the font. Their defaults are for stb_truetype, which the editor's kit draws with; the
font importers pass the others, since FreeType draws a game's text:

| Argument | For stb_truetype | For FreeType |
|---|---|---|
| `font_outlines` | `TRUE_TYPE`: a `glyf` table. CFF outlines are refused, because stb_truetype walks them in a buffer it sizes at 512 MiB instead of the table | `TRUE_TYPE_OR_CFF`: also the `CFF ` table of an `OTTO` file. The check reads its header, its first indexes and its top dictionary, which must lead to an outline for every glyph. A `CFF2` table is refused, also beside a `CFF ` one, since FreeType would read that one |
| `character_map_rule` | `STB_TRUETYPE`: a format 4 map as stb_truetype reads it, even where it departs from the specification | `OPENTYPE`: as the specification defines it, because the engine hands FreeType glyph ids. The search fields of the header are not read, and a segment's `idDelta` is added to an array entry |

`opentype_font::parse(data, rule)` takes the same rule. The two agree on most fonts.

The check shares `format4_glyph` and `format12_glyph` with the reader, so it vouches for exactly the glyphs the
rasteriser will be handed. A **composite glyph** is drawn from other glyphs, its components (an accented letter from the
letter and the accent), and a rasteriser loads each as often as it is named. Thirty glyphs that each name the next one
twice take 2^30 loads, so the check follows the components of every composite glyph, walking each glyph once. It reads
no other outline data (contours, points), so it cannot vouch for rasterising every glyph of a file that passes. It reads
the caller's bytes in place. It allocates only for a font with composite glyphs, eight bytes a glyph while it runs, and
for the message of a refusal.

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

### Fonts as assets

A game's font is a font document, `<name>.font.json`, that names a font file for each style, how the glyphs are drawn,
the characters the game expects, fallback fonts and the licence. `font_document.h` holds its model, a strict parser that
reports every failure with its JSON pointer and line, and a canonical writer. `register_asset_types()` registers three
asset types: the document (`conjure.text.font`, cooked when an export reaches it, with the tofu family as its pinned
fallback), and the font files and licence texts the document names, which are never cooked on their own. The document's
importer cooks one little-endian payload: the family's line metrics, licence record and fallbacks, each face's character
map, advances and kerning pairs, and the font programs of a DYNAMIC family or the baked pages of a RASTER or SDF one.
The loader decodes it into a `font_family` stamped with a new identity and works out its fallback chain. The type's
export inspector names the `freetype` runtime component for a DYNAMIC font, gives the family's licence notice, and
refuses a font its licence does not let a game ship. [Fonts and import](text/guides/fonts-and-import.md) covers each
step.

The engine font, Inter, is engine content: `engine/content/fonts/inter/inter.font.json` with its four faces and licence,
installed as `<bin>/engine` and mounted read-only as `engine://`.

### RASTER and SDF families

A family in one of these modes is baked at import with the installed rasteriser: coverage at every size times every
scale, or one distance field a glyph, packed into square one-byte pages. The payload then holds no font program, so an
exported game needs neither the font file nor FreeType for it, and draws only the characters that were baked.
`glyph_atlas` is the view of the pages. [Baking](text/guides/fonts-and-import.md#baking) covers the rules and bounds.

### Layout

`text_layout.h` lays out text in one style: each code point one glyph, from the first family of the fallback chain that
has it, kerned against its neighbour of the same face, with pen positions summed in font units and scaled once. Lines
end at line ends, wrap at a width, and are cut, ended with an ellipsis or set smaller when they do not fit. A
`layout_cache` keeps a fixed number of runs (1,024 by default), keyed by the text, the family's identity, the size, the
face and the limits, so measuring and then drawing a label lays it out once and a steady frame allocates nothing.
[Laying out text](text/guides/laying-out-text.md) covers the family, the tofu family, the chain and the cache.

### The glyph pool and the rasteriser

DYNAMIC glyphs are rasterised at the size they are drawn. The `glyph_pool` keeps them in 512 x 512 one-byte pages,
filled on demand: a frame looks up every glyph it draws, rasterises the misses across the job system in one call,
then draws them in that same frame. Pages are evicted least recently drawn first, never one drawn this frame, and the
pool grows to four times its pages while one frame needs it; text that will show soon is rasterised ahead; a frame has a
rasterising budget, past which a glyph draws its nearest cached size; and small text has four subpixel phases.
[The glyph pool](text/guides/glyph-pool.md) covers each rule.

The pool draws through the process's glyph rasteriser, a private interface (`glyph_rasteriser.h`) of contexts and
faces, one set per participant slot
([Threads and determinism](text/guides/glyph-pool.md#threads-and-determinism)). The engine installs
`conjure_freetype` behind it with `install_freetype_component()`, which refuses a library of another build by its
identity: the interface version, a hash of the C boundary and FreeType's version.
[The FreeType rasteriser](text/guides/freetype-rasteriser.md) covers the boundary and the check, and the
[FreeType page](../project-reference/third-party-dependencies/freetype.md) the library's pin and licences.

### Related

- README: `engine/src/text/README.md`
- C++ guide: [Text](text/guides/index.md), [Fonts and import](text/guides/fonts-and-import.md), [Laying out text](text/guides/laying-out-text.md), [The glyph pool](text/guides/glyph-pool.md), [The FreeType rasteriser](text/guides/freetype-rasteriser.md)
- 🛠 Handbook: [UI module](ui.md), [Editor Architecture](../editor/editor.md), [FreeType](../project-reference/third-party-dependencies/freetype.md)
<!-- doc-content:breakdown:end -->

## Threading Model

<!-- doc-content:threading:start -->
The byte reader, `read_face_metrics`, `format4_glyph`, `format12_glyph`, `check_font_data`, `parse_font_document`,
`write_font_document` and `format_diagnostic` are free functions over the caller's data, so any thread may call them on
data it owns or that nothing writes meanwhile. An `opentype_font` is read-only after `parse()`: its const members may be
called from any number of threads at once, but it must not be moved while another thread reads it. A `font_family` is
read-only and shared: copies may be read on any thread, and the identity counter that stamps each loaded payload is
atomic. A `glyph_atlas` is a read-only view of such a payload. `LOG_TEXT` may be logged under from any thread.

The rest is main-thread only:

- `register_asset_types()`, at startup; the importers then run where the asset database runs them.
- A `layout_cache`, and the `laid_out_text` it returns, which is valid until the cache's next call.
- A `glyph_pool`, except the work `rasterise()` and `start_prewarm()` hand their job system. Each participant slot, one
  for each thread that rasterises in a batch, uses its own rasteriser context, faces and scratch buffer, and the calling
  thread packs the results after the join in request order, so the pages are identical whatever the worker count
  ([Threads and determinism](text/guides/glyph-pool.md#threads-and-determinism)). `begin_frame()` first waits for the
  prewarm jobs, which is why it may destroy faces of payloads only the pool still holds.
- `install_freetype_component()` and `uninstall_glyph_rasteriser()`, between frames. The installed rasteriser is one
  process-wide shared pointer behind a mutex; a pool picks it up at `begin_frame()` and keeps it, with its contexts and
  faces, until its next `begin_frame()` or its destruction, so shutdown destroys the pools, uninstalls, then unloads
  the library.
<!-- doc-content:threading:end -->

## Extension Points

<!-- doc-content:extensions:start -->
- **Font tables.** Code that needs another table reads it through `opentype_font::table(tag)` and the byte reader, as
  the editor kit's glyph-substitution reader does for `GSUB`; a reader that hands its glyphs to stb_truetype must
  compute them with `format4_glyph` and `format12_glyph`, so that it agrees with the rasteriser and with the font
  check.
- **The glyph rasteriser.** The pool and the import's bake draw through the private interface in
  `engine/src/text/glyph_rasteriser.h`: a `glyph_rasteriser` makes a `glyph_rasteriser_context` per participant slot, a
  context makes `glyph_face`s from font programs, and a face measures and renders one glyph at a time, as coverage or as
  a distance field. `detail::install_glyph_rasteriser()` installs one for the process. The engine installs only
  `conjure_freetype` through it; the tests install a deterministic fake.
- **Runtime components.** `conjure_freetype` is the engine's one runtime component. Another would follow its pattern:
  a C boundary with an identity check, a row in the engine's runtime component table, an entry in the allowlist of
  runtime-loaded components, an export inspector that names it, and a third-party registration with
  `COMPONENT <name>` so its credit ships only with it
  ([Third-Party Dependencies](../project-reference/third-party-dependencies/index.md#licence-and-third-party-notices)).
- **Document members.** A new font document member is added to the model, the parser's tables and the canonical
  writer together, with a format version step when old engines must refuse it; the round-trip case keeps the three in
  agreement.
<!-- doc-content:extensions:end -->

## Testing

<!-- doc-content:testing:start -->
`tests/text/` builds `conjure_text_tests`, one `test_<header>.cpp` per public header plus the component, include and
engine content cases, and `conjure_header_check` compiles every public header on its own. Most fonts are built by hand
by `conjure/testing/truetype_builder.h` (`make_ligature_font` and its options), in `conjure_test_support`; the cases
that need a real face read the engine font, Inter, from the `engine/` folder installed beside the test executable.

| File | Covers |
|---|---|
| `test_byte_reader.cpp` | reads give 0 outside the data, every read at the last bytes and one past them |
| `test_opentype_font.cpp` | the parsed test font (glyphs, metrics, advances, character map); each refusal, a character map or advances cut short to the byte; `read_face_metrics` and the 16 to 16384 em range; format 4 mapped as stb_truetype maps it (an entry taken without its `idDelta`, zero search fields, a lookup that would leave the map) and as OpenType defines it; `characters()`; moves; kerning through the `kern` table and GPOS formats 1 and 2, extension lookups, lookup order, saturation, script order, refusals of structures that leave their table; `kerning_pairs` against `kerning()` and its bounds; Inter's known pairs |
| `test_font_check.cpp` | the hand-built fonts accepted for the characters they map, the named characters deciding which glyphs are computed, each refusal, composite glyphs, CFF outlines and the two character map rules, and a passing check of a font without composites that allocates nothing (`conjure/testing/allocation_scope.h`) |
| `test_font_document.cpp` | canonical round trip byte for byte, every member read, defaults, canonical rewrite of any order and spacing, escaped control characters; each refusal with its code, pointer and line (modes, version, format, not JSON, unknown and repeated members, the regular face, paths, fallbacks, ranges, values out of range); every failure of one parse in line order, 100 at most; the glyph list; diagnostic formatting; names and glyph set ranges |
| `test_text_layout.cpp` | the tofu family, shared payloads and identities, a new identity for a reload at a reused address; fallback chains, styles, missing characters and the global fallback; pen positions with kerning, lines, wrapping, the three overflow modes, refusals, runs kept per family, size and width, least-recently-used eviction, and a hit or a fitting eviction that allocates nothing |
| `test_font_importer.cpp` | cooked metrics equal to the reader's for every character, glyph and pair; every face's own tables, glyph sets, ranges and the glyph list, kerning below U+3000, GPOS kerning cooked; fallbacks and one that appears later; the family name from the `name` table; the licence record; refusals naming the document and the file; a deterministic import reading side files; a damaged payload refused and a new identity per load; the font file and licence importers |
| `test_register.cpp` | the three types, their flags and the importers; the export inspector's component, notice and refusal for each licence type; a database import through a committed `.meta`; uninstalling the rasteriser; `install_freetype_component` refusing an unloaded library and one without the entry points |
| `test_glyph_pool.cpp` | each rule of [the glyph pool](text/guides/glyph-pool.md): requests drawn in their frame, EMPTY and TOFU, no rasteriser, eviction, growth, giving pages back and the full pool, prewarming, the budget, subpixel phases, a warm frame that allocates nothing, identical pages at 0, 2 and 8 workers, a reload mid-frame, a 64 KiB scrolled text, oversized glyphs, a second `rasterise()`, rasteriser changes, clamped counts; with `conjure_freetype`, Inter's glyphs against `data/dynamic_glyph_hashes.json` and a warm frame that allocates nothing |
| `test_glyph_bake.cpp` | what a RASTER or SDF import bakes: a DYNAMIC family's pixels and metrics, distance fields, overlapping contours, the sizes, every refusal and bound, identical bytes with and without jobs, and 10,000 mutated payloads (`[slow]`) |
| `test_glyph_atlas.cpp` | the baked pages, the size a text draws from, scale misses, and lookups that allocate nothing |
| `test_freetype_component.cpp` | the component's identity and exports, allocation only through the services, subpixel shifts, a mismatched caller refused, install and rasterise through the engine, a component of another hash refused, distance fields and their bounds, the refusal corpus, and 10,000 mutated fonts (`[slow]`) |
| `test_freetype_includes.cpp` | no FreeType header included outside `engine/src/text/freetype/` |
| `test_engine_content.cpp` | every installed engine content file has a committed `.meta` naming a text importer, the engine font document is canonical, and it imports through a read-only `engine://` mount |
| `test_log_category.cpp` | `LOG_TEXT` registered as `text` and reaching the sinks under that name |

`conjure_text_test_fakes` (`conjure::text_test_fakes`, `tests/text/support/`) is a deterministic fake rasteriser
installed behind the private interface: box glyphs whose size follows the glyph and the em, one glyph with no ink
(`FAKE_EMPTY_GLYPH`), one it refuses (`FAKE_REFUSED_GLYPH`), counters of what it made and did, and
`scoped_fake_rasteriser`, which installs it for a case. The UI tests link it too. The tests also build
`conjure_freetype_altered`, a copy of the component with another interface hash, into a folder of its own, never
beside the executables, and the CMake file holds the component's two dependency rules to their target names.

Cases tagged `[slow]` get the CTest label `slow` from a side file, so the default presets skip them and the nightly
presets run them. The pool's warm-frame case is the module's entry in `tools/portability/memory_budgets.json`. The
editor kit's own font cases, for the characters it bakes, stay in the editor tests (`test_font_loader.cpp`).

```
python tools/build.py --target conjure_text_tests
ctest --test-dir <build dir> -R "^text\."
```
<!-- doc-content:testing:end -->
