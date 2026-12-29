[Engine](../../../engine.md) → [Text](../../text.md) → [Text](index.md)

# Fonts and import
<!-- doc-template:guide -->

|---|---|
| Name | Fonts and import |
| Module | Text |
| `#include` | `conjure/text/font_document.h`, `conjure/text/glyph_atlas.h`, `conjure/text/opentype_font.h`, `conjure/text/register.h`, `conjure/text/text_layout.h` |
| Overview | [Text](../../text.md) |

<!-- doc-content:purpose:start -->
A game's font is a **font document**, `<name>.font.json`: a short JSON file that names one font file for each style (the
**faces**), how their glyphs are drawn, the characters the game expects to draw, the fonts to fall back to and the
licence. This page covers the document's model, strict
parser and canonical writer (`conjure/text/font_document.h`), the kerning the OpenType reader adds for the importer
(`conjure/text/opentype_font.h`), and the three asset types with their importers, the cooked payload and the export
inspector (`conjure/text/register.h`), whose result loads as a `font_family` (`conjure/text/text_layout.h`).
Everything is in `namespace conjure::text`. [Laying out text](laying-out-text.md) reads the family.
<!-- doc-content:purpose:end -->

## Syntax

<!-- doc-content:syntax:start -->
<a id="quick-example"></a>

```cpp
#include "conjure/text/font_document.h"

#include <string>
#include <string_view>

using namespace conjure;
using namespace conjure::text;

// A font document in its canonical form, or an error whose message lists every diagnostic, one line each.
core::result<std::string> canonical_font_document(std::string_view text, std::string_view file) {
    CONJURE_TRY_ASSIGN(const font_document document, parse_font_document(text, file));
    return write_font_document(document);
}
```
<!-- doc-content:syntax:end -->

## At a glance

<!-- doc-content:at_a_glance:start -->
| You want to... | Use |
|---|---|
| Read a font document | `parse_font_document(text, file)`; pass a `std::vector<font_diagnostic>` to get each failure as a record |
| Show a failure to a person | `format_diagnostic(diagnostic)`: `<file>:<line>: <pointer>: <sentence>` |
| Write a document back | `write_font_document(document)`: the canonical text |
| Read a setting with its default | `font_document::effective_mode()`, `effective_hinting()`, `effective_subpixel_below_px()`, `effective_glyph_sets()`, `effective_closure()`, `effective_licence_type()`; for the baked modes `effective_raster_sizes()`, `effective_raster_scales()`, `effective_antialias()`, `effective_bake_em_px()`, `effective_spread_px()`, `effective_page_size()`, `effective_padding_px()`, `effective_max_pages()` |
| Read a generated glyph list | `parse_font_glyph_list(text, file)` |
| List a glyph set's characters | `glyph_set_ranges(set)` |
| Kern two glyphs | `opentype_font::kerning(left, right)`; `has_kerning()` first |
| Kern a whole glyph list | `opentype_font::kerning_pairs(glyphs)` |
| Register the font types and importers | `register_asset_types(types, importers, &jobs)` |
| Read a baked family's pages | `glyph_atlas` ([The baked pages](#the-baked-pages)) |
| Use a font from a component or a script | `font_ref`, an `assets::asset_ref<font_family>` |
<!-- doc-content:at_a_glance:end -->

## Variables and Properties

<!-- doc-content:variables:start -->
`font_document` holds the members a document holds, and only those: every optional member is a `std::optional`, so
a document that leaves a member out is written back without it. `faces.regular` is the one required member.

| Member | Field | Value | Default (`effective_*`) |
|---|---|---|---|
| `"format"`, `"version"` | none: checked, then written back as `FONT_DOCUMENT_FORMAT` (`"conjure.font"`) and `FONT_DOCUMENT_VERSION` (1) | a string; a whole number from 1 to the newest version | none, both are required |
| `"name"` | `name` | a non-empty string | the face's own family name |
| `"faces"` | `faces` (`font_faces`): `regular`, `bold`, `italic`, `boldItalic` | paths relative to the document | `regular` is required; a style left out draws with it |
| `"licence"` | `licence` (`font_licence`): `type`, `file`, `copyright`, `notice`, `noticeFile` | a `font_licence_type` name, a path, one line of text, free text, a path | `UNDECLARED` |
| `"origin"` | `origin` (`font_origin`): `from`, `entry`, `sha256` | where the files came from, `"PROJECT"`, `"LIBRARY"` (with its `entry`) or `"ENGINE"`, and each file's SHA-256; written by tools | none |
| `"render"` | `render` (`font_render_settings`): `mode`, `hinting`, `subpixelBelowPx`, `dynamic`, `raster`, `sdf` | `"DYNAMIC"`, `"RASTER"` or `"SDF"`; `"LIGHT"` or `"NONE"`; 0 to `MAX_SUBPIXEL_BELOW_PX` (4096); the blocks of each mode | `DYNAMIC`, `LIGHT` (always `NONE` for SDF), `DEFAULT_SUBPIXEL_BELOW_PX` (24) |
| `"glyphs"` | `glyphs` (`font_glyphs`): `sets`, `ranges`, `closure` | `font_glyph_set` names, none twice; `[first, last]` pairs of code points up to `MAX_FONT_CODE_POINT`; whether the generated glyph list counts | `LATIN_1` and `GENERAL_PUNCTUATION`, none, `true` |
| `"atlas"` | `atlas` (`font_atlas`): `pageSize`, `paddingPx`, `maxPages` | a power of two from 256 to 4096; 0 to 8; at least 1 | 1024, 1 and 16 (`DEFAULT_ATLAS_*`), read by the baked modes only |
| `"fallback"` | `fallback` | paths of font documents, `assets://` or `engine://`, none twice and not this one | none |
| `"notes"` | `notes` | free text | none |

Each mode has a block of settings under `render`, and only the active mode's is read. The others are checked and kept,
so a document that switches back has the settings it had:

| Block | Settings | Default |
|---|---|---|
| `dynamic` | `prewarm`: `"CLOSURE"` cooks the glyph list into the family, to be [rasterised ahead](glyph-pool.md#rasterising-ahead) | nothing |
| `raster` | `sizes`: `"AUTO"` or positive pixel sizes at scale 1; `scales`: positive numbers; `antialias`. At most `MAX_FONT_SIZE_COUNT` (256) sizes and as many scales | `AUTO`, `DEFAULT_RASTER_SCALES` (0.667, 0.833, 1, 1.333, 2), `true` |
| `sdf` | `bakeEmPx`, 1 to `MAX_SDF_BAKE_EM_PX` (4096); `spreadPx`, `MIN_SDF_SPREAD_PX` (2) to `MAX_SDF_SPREAD_PX` (32) | 48 and 6 |

The glyph sets are named blocks of Unicode:

| Set | Characters |
|---|---|
| `BASIC_LATIN` | U+0020 to U+007E |
| `LATIN_1` | U+0020 to U+007E and U+00A0 to U+00FF |
| `LATIN_EXTENDED_A` | U+0100 to U+017F |
| `GREEK`, `CYRILLIC` | U+0370 to U+03FF, U+0400 to U+04FF |
| `GENERAL_PUNCTUATION`, `CURRENCY` | U+2000 to U+206F, U+20A0 to U+20CF |
| `CJK_SYMBOLS`, `HIRAGANA`, `KATAKANA` | U+3000 to U+303F, U+3040 to U+309F, U+30A0 to U+30FF |
| `CJK_UNIFIED`, `HANGUL` | U+4E00 to U+9FFF, U+AC00 to U+D7AF |
<!-- doc-content:variables:end -->

<!-- doc-content:body:start -->
## The font document

The engine font, `engine://fonts/inter/inter.font.json`, is a complete example:

```json
{
  "format": "conjure.font",
  "version": 1,
  "name": "Inter",
  "faces": {
    "regular": "Inter-Regular.ttf",
    "bold": "Inter-Bold.ttf",
    "italic": "Inter-Italic.ttf",
    "boldItalic": "Inter-BoldItalic.ttf"
  },
  "licence": {
    "type": "OFL-1.1",
    "file": "LICENSE.txt",
    "copyright": "Copyright (c) 2016 The Inter Project Authors (https://github.com/rsms/inter)"
  },
  "render": {
    "mode": "DYNAMIC"
  },
  "glyphs": {
    "sets": ["LATIN_1", "GENERAL_PUNCTUATION"]
  }
}
```

`render.mode` decides when the glyphs become images:

- A **DYNAMIC** family is rasterised while the game runs, at the size it is drawn ([The glyph pool](glyph-pool.md)). It
  draws every character its faces have.
- A **RASTER** or **SDF** family is **baked**: the import makes the images ([Baking](#baking)), and the family draws
  only the characters the document lists, those of its glyph sets, its ranges and its glyph list. It needs no font file
  and no rasteriser in the game.

The **glyph list** is `<name>.glyphs.json` beside the document, for a tool to generate from what the project's texts
draw with the font: `"format"` `"conjure.font_glyphs"`, `"version"` 1, `"characters"` (code points), and `"sizesPx"` and
`"outlinesPx"`, all ascending. `parse_font_glyph_list()` reads it as strictly as a document. Nothing in the editor
writes one yet, and a project without one imports in silence. An engine document (`is_engine_font_document()`) has no
list, so `glyphs.closure` is refused there.

The licence types are `OFL-1.1`, `Apache-2.0`, `MIT`, `Ubuntu-font-1.0`, `CC0-1.0`, `COMMERCIAL_EMBED`,
`COMMERCIAL_BAKED` and `COMMERCIAL_DESKTOP`; `display_name(type)` gives the name the export's notices print ("SIL
Open Font License 1.1"). The engine does not interpret a licence: the type decides what the export lists and whether it
may ship the font ([The export inspector](#the-export-inspector)).

## The parser's contract

`parse_font_document(text, file)` is strict, and it says where every problem is.

- **Strict members.** A member the schema does not define is `FONT_MEMBER_UNKNOWN`, a member that appears twice in
  one object is `FONT_MEMBER_DUPLICATE`, and a missing `"version"`, `"faces"` or `"faces.regular"` is
  `FONT_MEMBER_MISSING`. A value of the wrong JSON type, outside its range or not one of its names is
  `FONT_VALUE_INVALID`.
- **No silent fallback.** `render.mode` `"MSDF"`, a reserved name, is `FONT_MODE_NOT_SUPPORTED`: the document is
  refused, never drawn as DYNAMIC instead. Any other unknown mode is `FONT_VALUE_INVALID`, and so is `hinting` `"LIGHT"`
  with SDF, whose outlines are baked unhinted.
- **Paths stay in the document's folder.** The faces, `licence.file` and `licence.noticeFile` are relative paths of
  `/`-separated names. An empty path, an empty, `.` or `..` name, a leading `/`, a `\` or `:`, or a control character is
  `FONT_PATH_INVALID`.
- **Format and version first.** A missing or foreign `"format"` is `FONT_FORMAT_INVALID`, and a `"version"` newer
  than `FONT_DOCUMENT_VERSION` is `UNSUPPORTED_VERSION`. When either fails, that is the only failure reported: a newer
  version may hold members this build does not know.
- **Every failure at once.** Otherwise every member is checked, so one parse reports every failure of a well-formed
  JSON text, `MAX_FONT_DIAGNOSTICS` (100) at most; a last diagnostic with the code `NONE` then says how many more there
  are. Text that is not JSON, or not UTF-8, gives one `FONT_JSON_INVALID`.

Each failure is a `font_diagnostic`: its `code`, the `file` as the caller named it, the member's JSON `pointer`
(`"/render/mode"`, with `~` and `/` in a name escaped as `~0` and `~1`; `""` for the document itself, which
`format_diagnostic()` prints as `/`) and the 1-based `line` of the member's key. A missing member gives the line of its parent's key, and text that is not JSON the line
where reading failed. The diagnostics come ordered by line.

```cpp
#include "conjure/text/font_document.h"

#include <string>
#include <string_view>
#include <vector>

using namespace conjure;
using namespace conjure::text;

// Each failure as "fonts/a.font.json:4: /faces/regular: 'faces' must name the 'regular' face".
std::vector<std::string> font_document_problems(std::string_view text, std::string_view file) {
    std::vector<font_diagnostic> diagnostics = {};
    if (parse_font_document(text, file, diagnostics).has_value()) {
        return {};                                  // the vector was cleared and stays empty
    }
    std::vector<std::string> lines = {};
    for (const font_diagnostic &diagnostic : diagnostics) {
        lines.push_back(format_diagnostic(diagnostic));
    }
    return lines;
}
```

On failure the returned error carries the first diagnostic's code (of category `text.font`) and every diagnostic as
one `format_diagnostic()` line, so the two-argument form loses nothing a person reads. The vector is cleared first and
left empty on success.

> [!NOTE]
> `core::json` keeps no source positions, so the parser reads the text with yyjson itself, privately. Lines are
> counted in the caller's text, so an escaped `\n` inside a string does not move the lines after it.

## The canonical writer

`write_font_document(document)` writes the format and the current version, then the members the document holds in
the schema's order: objects one member per line with two-space indentation, arrays of plain values on one line, LF
line ends and a final line end. Parsing the result gives the document back, and writing a parsed canonical text gives
the same bytes, so an editor or a tool can rewrite a document without churning it in source control. Control
characters in strings are escaped and read back.

## Kerning

**Kerning** is the space a font adds or removes between two particular glyphs ("AV" sits closer than "AH").
The third argument to `opentype_font::parse` controls whether the font supplies pair adjustments.

- `kerning_tables::READ` is the default and the font importer's choice. The parser checks the structures
  a kerning query will read.
- `kerning_tables::SKIP` suits text drawn without kerning. The editor uses it when adding glyphs to the
  kit's fonts. A damaged pair lookup can then leave the glyphs usable. The parser still checks the table
  bounds and character map. `has_kerning()` returns false, `kerning()` returns zero, and `kerning_pairs()`
  returns an empty list.

With `READ`, the parser chooses the source of the adjustments as follows.

| Source | When |
|---|---|
| GPOS `kern` feature | the font's GPOS table has a `kern` feature with lookups, read from the default language system of the `latn` script, else of `DFLT`, the first of them that lists `kern` lookups |
| legacy `kern` table | no such feature: the first horizontal format 0 subtable |

From GPOS, the pair adjustment lookups (type 2, formats 1 and 2) of the feature are read, extension lookups (type 9)
included. Lookups apply in lookup-list order: within one lookup the first subtable that applies to the pair wins, and
the lookups' adjustments add up. Only the first glyph's `XAdvance` is read, for horizontal left-to-right text; other
lookup types are skipped. `kerning(left, right)` gives the value in font units, added to the left glyph's advance when
`right` follows it, 0 for a pair the font does not kern, and saturated at the `i16` range.

`kerning_pairs(glyphs)` gives every ordered pair of a glyph list that `kerning()` does not give 0, exactly as it gives
it: left glyphs in list order, and for each the right glyphs in list order, as `glyph_kerning { left, right, value }`.
It reads each subtable's coverage and classes once per glyph instead of once per pair, which is why the importer uses
it. The work still grows with the square of the glyphs, so it answers `OUT_OF_RANGE`, with a sentence saying why, when
the subtables times the ordered pairs come to more than `MAX_KERNING_READS` (2^28): 256 subtables for 1,024 glyphs, for
example.

```cpp
#include "conjure/text/opentype_font.h"

using namespace conjure;
using namespace conjure::text;

// Inter's regular face kerns "AV" by -140 units of its 2048-unit em.
i16 kerning_of_av(const opentype_font &font) {
    if (!font.has_kerning()) {
        return 0;
    }
    return font.kerning(font.glyph_for(U'A'), font.glyph_for(U'V'));
}
```

With `READ`, `parse()` refuses a malformed kerning structure with `INVALID_ARGUMENT`, the message naming `'GPOS'` or
`'kern'`. A file may name the same feature, lookup or subtable over and over, so the reader reads each feature once and
notes each lookup once, skips a subtable its lookup has already named, and refuses:

- `kern` features that together list more than 65,535 lookups, as many as a lookup list can hold;
- `kern` lookups that list more than `MAX_KERNING_SUBTABLES` (4096) subtables, repeated ones and those of a format the
  reader skips included. Inter needs a few dozen.

So the parse and one query stay bounded whatever a hostile file's offsets alias.

## The asset types and importers

`register_asset_types(types, importers, jobs)` registers three asset types and their importers. `jobs` is the job system
a RASTER or SDF family is baked on, which must outlive the importers; without one a bake runs on the importing thread.
The engine's assets subsystem calls it on the main thread at startup; a tool that imports fonts does the same. Its
errors are those of the two registries (`TYPE_DUPLICATE` for a second registration).

| Type | Importer | Claims | Flags | Payload |
|---|---|---|---|---|
| `FONT_TYPE_NAME`, `"conjure.text.font"` | `FONT_IMPORTER_ID` | `.font.json` | `COOK_WHEN_REFERENCED`, `PINNED_FALLBACK`, `RELOAD_WITH_DEPENDENCIES` | the family payload; loads as a `font_family` |
| `FONT_FILE_TYPE_NAME`, `"conjure.text.font_file"` | `FONT_FILE_IMPORTER_ID` | `.ttf`, `.otf` | `EXCLUDE_FROM_PACK` | the file's facts as canonical JSON |
| `FONT_LICENCE_TYPE_NAME`, `"conjure.text.font_licence"` | `FONT_LICENCE_IMPORTER_ID` | nothing | `EXCLUDE_FROM_PACK` | the licence text as it is |

A font document is cooked only when an export reaches it. Font files and licence texts are never cooked on their own:
the document's import reads them as side files and cooks what it needs into the family. The font file importer runs
the font check over printable ASCII, so a file no rasteriser may read is refused (`FONT_FACE_INVALID`) as soon as it is
added, and keeps the facts a person reads:

- from the `name` table: `family` and `style` (the typographic names before the plain ones), `version`, `copyright`,
  `licence` and `licenceUrl`;
- `fsType`, `weight` and `italic`, from `OS/2`, else the last two from `head`; and `variable`, whether the font has an
  `fvar` table;
- `glyphCount`, `unitsPerEm`, `ascender`, `descender`, `kerning`, and under `coverage` how many characters of each glyph
  set have a glyph.

Both importers let the check accept CFF outlines beside TrueType ones, since FreeType reads both, and read the character
map as OpenType defines it ([The font check](../../text.md#the-font-check)).

The licence importer claims no extension, so a project's own `.txt` files stay untouched: only a committed `.meta`
that names `FONT_LICENCE_IMPORTER_ID` reaches it. It keeps a UTF-8 text as it is, and refuses any other bytes with
`FONT_LICENCE_INVALID`.

The font type's pinned fallback is the tofu family (`font_family::create_fallback()`): text whose font is loading, or
failed, draws a missing-glyph box (**tofu**) for every character instead of nothing.

## What the document importer cooks

The font importer turns a document into one family payload, in this order:

1. It parses the document; a refusal is the parser's error with every diagnostic. It reads the glyph list, when the
   document takes one: a missing list is no warning, one that cannot be read is, and a damaged one fails the import.
2. It looks up the `fallback` documents, which become the family's dependencies. One that is not in the project is a
   warning. Its path is watched (`import_context::watch_path()`), so the font is imported again when it appears.
   Two fonts that list each other, directly or through a third, get the status `CYCLIC_DEPENDENCY`, and neither loads.
3. It reads each face the document names as a side file, runs the font check over printable ASCII and the listed
   characters, then parses it. A file that is no usable font is `FONT_FACE_INVALID`, whichever face it is for. A file it
   cannot read is `FONT_FACE_MISSING` for the regular face and a warning for the others, whose text then draws with the
   regular face. A variable font is a warning: only its default instance is drawn.
4. The family name is the document's `"name"`, else the regular face's `name` table (the typographic family, name ID 16,
   else the family, ID 1, from a Windows or Unicode record before a Macintosh Roman one, US English first), else the
   document's file name without `.font.json`. The line metrics are the regular face's.
5. Each face gets its own character map: the whole one for a DYNAMIC family, since a text a player types is in no list,
   and the listed characters the face has for a baked one. A listed character the face lacks is no warning: a block
   holds format characters and rare marks that few faces map, and the engine font would warn at every import.
6. Each face gets every glyph's advance and, when it kerns, `kerning_pairs()` over the glyphs of the listed characters
   below U+3000. The CJK, kana and Hangul sets are set on a fixed grid and not kerned. The pairs grow with the square of
   the glyphs, so at most 1,024 glyphs are kerned, those of the glyph sets first, and a warning counts the ones left
   out. When `kerning_pairs()` refuses the work, the face is cooked without kerning and the import warns
   `faces.regular '<path>' is drawn without kerning`, with the reason.
7. A DYNAMIC family keeps its faces' bytes, the font programs the rasteriser reads, and its prewarm list. A baked one is
   baked, and its font programs are dropped.
8. The licence record takes the effective type, the copyright line, the notice and the texts of `licence.file` and
   `licence.noticeFile`. A file that cannot be read is a warning, and the payload remembers it for the export. One that
   is not UTF-8 is `FONT_LICENCE_INVALID`.

A file whose SHA-256 is not the one `origin` records is a warning too. The import is deterministic, whatever the number
of workers.

## Baking

RASTER and SDF families are baked with the installed rasteriser, the one the glyph pool uses. Without one the import
fails with `FONT_RASTERISER_MISSING`. The bake measures every image, packs them in one fixed order into square one-byte
pages, and only then renders them across the job system.

| | RASTER | SDF |
|---|---|---|
| Images | coverage of each glyph at every size times every scale, rounded to a quarter pixel | one distance field of each glyph, at an em of `bakeEmPx` |
| Hinting | the document's | none |
| Subpixel phases | four below `subpixelBelowPx`, as the glyph pool draws, so it gives a DYNAMIC family's pixels | one |
| `antialias` `false` | coverage of a half and more becomes full, the rest none, in one phase | not read |

`sizes` `"AUTO"` takes the sizes of the glyph list. While there is none it bakes for text of 16 px. It warns only when
the document takes no list (an engine document, or `glyphs.closure` false) and is silent while a project's list is
missing, so the first sign is `RASTER_SCALE_MISS` when the text is drawn. The missing glyph of each face is always
baked, though the game UI draws the missing-glyph box in its place.

**Distance fields and contours.** FreeType can make one field of all of a glyph's edges, which is wrong where contours
overlap, or one of each contour and join them, which is wrong where a shape lies in a hole of another. The bake compares
the field with the glyph's coverage and keeps the better one. A glyph neither shows right is a warning, and RASTER and
DYNAMIC draw it as it is.

**A glyph that cannot be baked,** such as one of more than 16 em, which FreeType never renders, is left out with a
warning that names the first character. The family then no longer claims that character, so a fallback draws it, or it
shows as the missing-glyph box.

**What does not fit** fails with `FONT_BAKE_FAILED`, and the message says what to change: a glyph larger than a page,
more pages than `atlas.maxPages`, more than a million images, no size from 1 to 4096 px, or outlines so heavy that
drawing them all would take minutes.

### The baked pages

`glyph_atlas` (`conjure/text/glyph_atlas.h`) is the view of a baked family's pages. `page_count()`, `page_size()` and
`page_pixels(page)` give what to upload, once for a payload, since a page never changes. `size_at(sizePx)` says how text
of a size draws, and `find(size, glyph, phase, style)` where a glyph's image lies:

- A RASTER family draws from the smallest baked size at or above the text's, scaled down, and past the largest from that
  one, scaled up. A size at most a quarter pixel above a baked one draws from that one. At a baked size the image is
  unscaled and the pen snaps to pixels. Further off the text looks soft: `miss` is true, and
  `glyph_pool::report_scale_miss()` counts it and warns (`RASTER_SCALE_MISS`).
- A RASTER family baked with `antialias` `false`, a pixel font, is sampled nearest at its baked size and at every whole
  multiple of the largest one, as near as two sizes rounded to quarter pixels can tell. `nearest` is then true and
  `scale` exactly that whole number, so its pixels stay square. That is no miss, so nothing is counted and nothing warned about. Between two multiples it is
  sampled bilinearly, as every other text is.
- An SDF family draws every size from its one bake, with the `edgeGain` that keeps the edges one pixel wide.

The engine's UI subsystem uploads the pages when a font loads or reloads and releases them with the payload. A draw
command names a page by the payload's identity, so text painted before a reload never samples the new pages.

## The cooked payload

The payload of `conjure.text.font` is versioned twice: the asset type's version and the payload's own, both 3. Every
number is little-endian, written field by field:

```
"CJFF", u32 payload version
u8 mode, u8 hinting, u8 licence type, u8 NOTICE file unread, u32 subpixelBelowPx
i16 ascender, i16 descender, i16 lineGap, u16 0                     (the regular face's hhea, font units)
string familyName, copyright, notice, licenceText, noticeText, missingFallback     (u32 byte count, then UTF-8)
-- the head ends here --
u32 n, n x (u64, u64)                                               the fallback documents' ids, in list order
u32 face count, then each face, the regular one first:
  u8 style, u8 0, u16 unitsPerEm
  u32 n, n x (u32 code point, u16 glyph)                            ascending code points, glyph not 0
  u32 n, n x u16 advance                                            by glyph id, every glyph of the face
  u32 n, n x (u16 left, u16 right, i16 value)                       ascending (left, right), value not 0
  u32 n, n bytes                                                    the face's font program; none when baked
-- a DYNAMIC family ends with its prewarm list --
u32 n, n x u32 code point, u32 n, n x f32 pixel size                both empty without render.dynamic.prewarm
-- a baked one ends with its atlas --
u16 pageSize, u8 spreadPx, u8 antialias                             spreadPx 0 for RASTER
u16 n, n x u16 size in quarter pixels                               for SDF one, the bake's em
u32 n, n x glyph image                                              face, phase, size, glyph, page, rectangle, bearing
u16 n, n x pageSize x pageSize bytes                                the pages, rows top first
```

Layout reads its metrics from these tables only; the font program is there for the rasteriser. The loader decodes the
whole payload and refuses, with `PARSE_FAILURE` naming what is wrong, bytes the importer did not write: a wrong magic or
version, a value outside its enumeration, tables out of order, a glyph past the advance table, a glyph image outside its
page, text that is not UTF-8, or bytes left over. A DYNAMIC family also needs an installed rasteriser: without one the
load fails with `FONT_RASTERISER_MISSING` and one ERROR, and its text draws as boxes. The loader then stamps the family
with a new identity, so every load, a hot reload included, is a new family
([Laying out text](laying-out-text.md#the-font-family)).

## The export inspector

An export asks each cooked font what it needs, reading only the payload's head:

- A DYNAMIC family names the runtime component `FREETYPE_COMPONENT` (`"freetype"`), so an export that ships it ships
  the `conjure_freetype` library and its credit ([The FreeType rasteriser](freetype-rasteriser.md)).
- A baked family names no component.
- Each family gives at most one notice for the export's content notices: plain text, lines separated by `\n`, no final
  line end. It opens with the family name and the document's asset path, then the licence type's display name:

  | Licence type | Then |
  |---|---|
  | `OFL-1.1`, `Apache-2.0`, `MIT`, `Ubuntu-font-1.0` | the copyright line, a blank line and the licence file's text, and a blank line and the NOTICE file's text when the document names one |
  | `CC0-1.0` | nothing more |
  | `COMMERCIAL_EMBED`, `COMMERCIAL_BAKED` | no notice at all unless `licence.notice` is set |

  A non-empty `licence.notice` always ends the notice, after a blank line.
- A font that may not ship is **refused**, which fails the cook. The refusal lists every reason with its fix:

  | Reason | When |
  |---|---|
  | the licence is not declared | `UNDECLARED` |
  | the licence lets no game ship the font | `COMMERCIAL_DESKTOP` |
  | the licence allows baked glyphs only | `COMMERCIAL_BAKED` with a DYNAMIC document |
  | the licence's text is missing | a licence of the table's first row whose `licence.file` is not named, empty or unreadable |
  | the NOTICE file cannot be read | such a licence with a `licence.noticeFile` the import could not read |
  | a fallback is not in the project | the import found no document at a `fallback` path |

  Import, preview and play work under every licence type, and a font no export reaches is never inspected.
- A payload whose head cannot be read is a refusal naming why.

```
Inter (engine://fonts/inter/inter.font.json)
SIL Open Font License 1.1
Copyright (c) 2016 The Inter Project Authors (https://github.com/rsms/inter)

<the text of LICENSE.txt>
```
<!-- doc-content:body:end -->

## Functions

<!-- doc-content:functions:start -->
<a id="api-summary"></a>

| Signature (short) | Purpose |
|---|---|
| `result<font_document> parse_font_document(string_view text, string_view file, vector<font_diagnostic> &out)` | parse, with every diagnostic as a record |
| `result<font_document> parse_font_document(string_view text, string_view file)` | parse; the error's message holds every diagnostic |
| `result<font_glyph_list> parse_font_glyph_list(string_view text, string_view file)` | parse a generated glyph list |
| `bool is_engine_font_document(string_view file)` | a document of the engine's own content |
| `string write_font_document(const font_document &)` | the canonical text |
| `string format_diagnostic(const font_diagnostic &)` | `<file>:<line>: <pointer>: <sentence>` |
| `string_view font_error_name(font_error)` | `"FONT_MODE_NOT_SUPPORTED"`; `""` outside the enumeration |
| `string_view to_string(font_render_mode \| font_hinting \| font_glyph_set \| font_licence_type \| font_face_style \| font_prewarm \| font_origin_source)` | the names the document uses |
| `string_view display_name(font_licence_type)` | the name the notices print |
| `span<const code_point_range> glyph_set_ranges(font_glyph_set)` | a set's code points, ascending and disjoint |
| `result<opentype_font> opentype_font::parse(vector<byte> data, character_map_rule rule = character_map_rule::STB_TRUETYPE, kerning_tables kerning = kerning_tables::READ)` | read a face, optionally skipping kerning |
| `bool opentype_font::has_kerning() const` | the parser found kerning through GPOS or `kern` |
| `i16 opentype_font::kerning(u16 left, u16 right) const` | one pair, in font units |
| `result<vector<glyph_kerning>> opentype_font::kerning_pairs(span<const u16> glyphs) const` | every kerned pair of a list, or `OUT_OF_RANGE` past `MAX_KERNING_READS` |
| `result<void> register_asset_types(asset_type_registry &, importer_registry &, core::jobs::job_system *jobs = nullptr)` | the three types and importers |
| `glyph_atlas(const font_family &)`; `empty()`, `page_size()`, `page_count()`, `page_pixels(u16)`, `size_at(f32)`, `find(size, glyph, phase, style)` | a baked family's pages |
<!-- doc-content:functions:end -->

------------------------------------------

**See also:**

<!-- doc-content:related:start -->
- C++ guide: [Laying out text](laying-out-text.md), [The glyph pool](glyph-pool.md), [The FreeType rasteriser](freetype-rasteriser.md)
- C++ guide: [Database, importers and hot reload](../../assets/guides/database-and-import.md), [Cooking and packs](../../assets/guides/cooking-and-packs.md)
- 🛠 Handbook: [Text module](../../text.md)
<!-- doc-content:related:end -->
