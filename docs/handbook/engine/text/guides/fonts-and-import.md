[Engine](../../../engine.md) → [Text](../../text.md) → [Text](index.md)

# Fonts and import
<!-- doc-template:guide -->

|---|---|
| Name | Fonts and import |
| Module | Text |
| `#include` | `conjure/text/font_document.h`, `conjure/text/opentype_font.h`, `conjure/text/register.h`, `conjure/text/text_layout.h` |
| Overview | [Text](../../text.md) |

<!-- doc-content:purpose:start -->
A game's font is a **font document**, `<name>.font.json`: a short JSON file that names a font file (the **face**),
the blocks of characters the game draws with it and its licence. This page covers the document's model, strict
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
| Read a setting with its default | `font_document::effective_mode()`, `effective_hinting()`, `effective_subpixel_below_px()`, `effective_glyph_sets()`, `effective_licence_type()` |
| List a glyph set's characters | `glyph_set_ranges(set)` |
| Kern two glyphs | `opentype_font::kerning(left, right)`; `has_kerning()` first |
| Kern a whole glyph list | `opentype_font::kerning_pairs(glyphs)` |
| Register the font types and importers | `register_asset_types(types, importers)` |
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
| `"faces"` | `faces.regular` (`font_faces`) | a path relative to the document | none, required |
| `"licence"` | `licence` (`font_licence`): `type`, `file`, `copyright`, `notice` | a `font_licence_type` name, a path, one line of text, free text | `UNDECLARED` |
| `"render"` | `render` (`font_render_settings`): `mode`, `hinting`, `subpixelBelowPx`, `dynamic`, `raster`, `sdf` | `"DYNAMIC"`; `"LIGHT"` or `"NONE"`; 0 to `MAX_SUBPIXEL_BELOW_PX` (4096); the blocks of each mode | `DYNAMIC`, `LIGHT`, `DEFAULT_SUBPIXEL_BELOW_PX` (24) |
| `"glyphs"` | `glyphs.sets` (`font_glyphs`) | a list of `font_glyph_set` names, none twice | `LATIN_1` and `GENERAL_PUNCTUATION` |
| `"atlas"` | `atlas` (`font_atlas`): `pageSize`, `paddingPx`, `maxPages` | a power of two from 256 to 4096; 0 to 8; at least 1 | 1024, 1 and 16 (`DEFAULT_ATLAS_*`), read by the baked modes only |
| `"notes"` | `notes` | free text | none |

`render.raster` (`sizes` as `"AUTO"` or positive pixel sizes, positive `scales`, `antialias`), `render.sdf`
(`bakeEmPx` from 1 to `MAX_SDF_BAKE_EM_PX`, `spreadPx` from `MIN_SDF_SPREAD_PX` to `MAX_SDF_SPREAD_PX`) and `atlas`
belong to the RASTER and SDF modes. This build refuses those modes, but it validates their blocks and keeps them, so a
document that switches back to DYNAMIC keeps the settings it had. `render.dynamic` holds no setting yet; an empty block
is kept as written.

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
    "regular": "Inter-Regular.ttf"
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

A DYNAMIC family is rasterised while the game runs, at the size it is drawn ([The glyph pool](glyph-pool.md)). The
licence types are `OFL-1.1`, `Apache-2.0`, `MIT`, `Ubuntu-font-1.0`, `CC0-1.0`, `COMMERCIAL_EMBED`,
`COMMERCIAL_BAKED` and `COMMERCIAL_DESKTOP`; `display_name(type)` gives the name the export's notices print ("SIL
Open Font License 1.1"). The engine does not interpret a licence: the type decides what the export lists.

## The parser's contract

`parse_font_document(text, file)` is strict, and it says where every problem is.

- **Strict members.** A member the schema does not define is `FONT_MEMBER_UNKNOWN`, a member that appears twice in
  one object is `FONT_MEMBER_DUPLICATE`, and a missing `"version"`, `"faces"` or `"faces.regular"` is
  `FONT_MEMBER_MISSING`. A value of the wrong JSON type, outside its range or not one of its names is
  `FONT_VALUE_INVALID`.
- **Members a later version reads** are refused as `FONT_NOT_YET_SUPPORTED`, and the message names the member:
  `"origin"`, `"fallback"`, `faces.bold`, `faces.italic`, `faces.boldItalic`, `glyphs.ranges`, `glyphs.closure`,
  `licence.noticeFile` and `render.dynamic.prewarm`.
- **No silent fallback.** `render.mode` `"RASTER"` or `"SDF"`, and the reserved `"MSDF"`, are
  `FONT_MODE_NOT_SUPPORTED`: the document is refused, never drawn as DYNAMIC instead. Any other mode name is
  `FONT_VALUE_INVALID`.
- **Paths stay in the document's folder.** `faces.regular` and `licence.file` are relative paths of `/`-separated
  names. An empty path, an empty, `.` or `..` name, a leading `/`, a `\` or `:`, or a control character is
  `FONT_PATH_INVALID`.
- **Format and version first.** A missing or foreign `"format"` is `FONT_FORMAT_INVALID`, and a `"version"` newer
  than `FONT_DOCUMENT_VERSION` is `UNSUPPORTED_VERSION`. When either fails, that is the only failure reported: a newer
  version may hold members this build does not know.
- **Every failure at once.** Otherwise every member is checked, so one parse reports every failure of a well-formed
  JSON text. Text that is not JSON, or not UTF-8, gives one `FONT_JSON_INVALID`.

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

**Kerning** is the space a font adds or removes between two particular glyphs ("AV" sits closer than "AH"). Neither
stb_truetype nor FreeType reads it fully, so `opentype_font` does, and `parse()` checks every structure a kerning
query reads: a query never leaves the data.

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

`parse()` refuses a font whose kerning tables do not fit with `INVALID_ARGUMENT`, the message naming `'GPOS'` or
`'kern'`. A file may name the same feature, lookup or subtable over and over, so the reader reads each feature once and
notes each lookup once, skips a subtable its lookup has already named, and refuses:

- `kern` features that together list more than 65,535 lookups, as many as a lookup list can hold;
- `kern` lookups that list more than `MAX_KERNING_SUBTABLES` (4096) subtables, repeated ones and those of a format the
  reader skips included. Inter needs a few dozen.

So the parse and one query stay bounded whatever a hostile file's offsets alias.

## The asset types and importers

`register_asset_types(types, importers)` registers three asset types and their importers. The engine's assets
subsystem calls it on the main thread at startup; a tool that imports fonts does the same. Its errors are those of
the two registries (`TYPE_DUPLICATE` for a second registration).

| Type | Importer | Claims | Flags | Payload |
|---|---|---|---|---|
| `FONT_TYPE_NAME`, `"conjure.text.font"` | `FONT_IMPORTER_ID` | `.font.json` | `COOK_WHEN_REFERENCED`, `PINNED_FALLBACK` | the family payload; loads as a `font_family` |
| `FONT_FILE_TYPE_NAME`, `"conjure.text.font_file"` | `FONT_FILE_IMPORTER_ID` | `.ttf` | `EXCLUDE_FROM_PACK` | the file's facts as canonical JSON |
| `FONT_LICENCE_TYPE_NAME`, `"conjure.text.font_licence"` | `FONT_LICENCE_IMPORTER_ID` | nothing | `EXCLUDE_FROM_PACK` | the licence text as it is |

A font document is cooked only when an export reaches it. Font files and licence texts are never cooked on their own:
the document's import reads them as side files and cooks what it needs into the family. The font file importer runs
the font check over printable ASCII, so a file no rasteriser may read is refused (`FONT_FACE_INVALID`) as soon as it is
added, and keeps a few facts a person reads: `family`, `glyphCount`, `unitsPerEm`, `ascender`, `descender`, `kerning`,
and under `coverage` how many characters of each glyph set have a glyph. `.otf` is not claimed.

The licence importer claims no extension, so a project's own `.txt` files stay untouched: only a committed `.meta`
that names `FONT_LICENCE_IMPORTER_ID` reaches it. It keeps a UTF-8 text as it is, and refuses any other bytes with
`FONT_LICENCE_INVALID`.

The font type's pinned fallback is the tofu family (`font_family::create_fallback()`): text whose font is loading, or
failed, draws a missing-glyph box (**tofu**) for every character instead of nothing.

## What the document importer cooks

The font importer turns a document into one family payload, in this order:

1. It parses the document; a refusal is the parser's error with every diagnostic.
2. It reads `faces.regular` as a side file of the document: `FONT_FACE_MISSING` names the path when it cannot. It
   runs the font check over printable ASCII and every character of the glyph sets, then parses the face; a refusal of
   either is `FONT_FACE_INVALID`.
3. The family name is the document's `"name"`, else the face's `name` table (the typographic family, name ID 16,
   else the family, ID 1, from a Windows or Unicode record before a Macintosh Roman one, US English first), else the
   document's file name without `.font.json`.
4. The licence record takes the effective type, the copyright line and the notice. `licence.file` is read as a side
   file: a file that cannot be read imports with a warning and no licence text (the export decides what may ship), and
   one that is not UTF-8 is `FONT_LICENCE_INVALID`.
5. The character map keeps every character of the effective glyph sets that the face maps. A character the face lacks
   is left out and draws the missing glyph, without a warning: a block holds format characters and rare marks that few
   faces map, and the engine font would warn at every import.
6. Every glyph's advance, then, when the face kerns, `kerning_pairs()` over the distinct glyphs of the characters
   below U+3000. The pair search grows with the square of the glyphs, so the CJK, kana and Hangul sets, which are set
   on a fixed grid, are not kerned. When `kerning_pairs()` refuses the work, the family is cooked without kerning and
   the import warns `faces.regular '<path>' is drawn without kerning`, with the reason.
7. The face's bytes, the font program the rasteriser reads.

The import is deterministic. A DYNAMIC family draws only the characters of its sets.

## The cooked payload

The payload of `conjure.text.font` is versioned twice: the asset type's version and the payload's own, both 1. Every
number is little-endian, written field by field:

```
"CJFF", u32 payload version
u8 mode, u8 hinting, u8 licence type, u8 0, u32 subpixelBelowPx
u16 unitsPerEm, i16 ascender, i16 descender, i16 lineGap           (hhea, font units)
string familyName, string copyright, string notice, string licenceText (u32 byte count, then UTF-8)
-- the head ends here --
u32 n, n x (u32 code point, u16 glyph)                              ascending code points, glyph not 0
u32 n, n x u16 advance                                              by glyph id, every glyph of the face
u32 n, n x (u16 left, u16 right, i16 value)                         ascending (left, right), value not 0
u32 n, n bytes                                                      the face's font program
```

Layout reads its metrics from these tables only; the font program is there for the rasteriser. The loader decodes the
whole payload and refuses, with `PARSE_FAILURE` naming what is wrong, bytes the importer did not write: a wrong magic
or version, a value outside its enumeration, tables out of order, a glyph past the advance table, text that is not
UTF-8, or bytes left over. It then stamps the family with a new identity, so every load, a hot reload included, is a
new family ([Laying out text](laying-out-text.md#the-font-family)).

## The export inspector

An export asks each cooked font what it needs, reading only the payload's head:

- A DYNAMIC family names the runtime component `FREETYPE_COMPONENT` (`"freetype"`), so an export that ships it ships
  the `conjure_freetype` library and its credit ([The FreeType rasteriser](freetype-rasteriser.md)).
- Each family gives at most one notice for the export's content notices: plain text, lines separated by `\n`, no final
  line end. It opens with the family name and the document's asset path, then the licence type's display name:

  | Licence type | Then |
  |---|---|
  | `OFL-1.1`, `Apache-2.0`, `MIT`, `Ubuntu-font-1.0` | the copyright line, a blank line and the licence file's text |
  | `CC0-1.0` | nothing more |
  | the commercial types, `UNDECLARED` | no notice at all unless `licence.notice` is set |

  A non-empty `licence.notice` always ends the notice, after a blank line.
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
| `string write_font_document(const font_document &)` | the canonical text |
| `string format_diagnostic(const font_diagnostic &)` | `<file>:<line>: <pointer>: <sentence>` |
| `string_view font_error_name(font_error)` | `"FONT_MODE_NOT_SUPPORTED"`; `""` outside the enumeration |
| `string_view to_string(font_render_mode \| font_hinting \| font_glyph_set \| font_licence_type)` | the names the document uses |
| `string_view display_name(font_licence_type)` | the name the notices print |
| `span<const code_point_range> glyph_set_ranges(font_glyph_set)` | a set's code points, ascending and disjoint |
| `bool opentype_font::has_kerning() const` | the font kerns through GPOS or `kern` |
| `i16 opentype_font::kerning(u16 left, u16 right) const` | one pair, in font units |
| `result<vector<glyph_kerning>> opentype_font::kerning_pairs(span<const u16> glyphs) const` | every kerned pair of a list, or `OUT_OF_RANGE` past `MAX_KERNING_READS` |
| `result<void> register_asset_types(asset_type_registry &, importer_registry &)` | the three types and importers |
<!-- doc-content:functions:end -->

------------------------------------------

**See also:**

<!-- doc-content:related:start -->
- C++ guide: [Laying out text](laying-out-text.md), [The glyph pool](glyph-pool.md), [The FreeType rasteriser](freetype-rasteriser.md)
- C++ guide: [Database, importers and hot reload](../../assets/guides/database-and-import.md), [Cooking and packs](../../assets/guides/cooking-and-packs.md)
- 🛠 Handbook: [Text module](../../text.md)
<!-- doc-content:related:end -->
