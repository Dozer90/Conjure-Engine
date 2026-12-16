# text

Fonts and text for the game UI and, later, world text (`docs/design/19_ui_system.md` 3.1, 12). Static library
`conjure::text`, namespace `conjure::text`, depends on `conjure::core` and `conjure::assets`; no FreeType (the
`conjure_freetype` component is loaded at run time, 12.1.15) and no ImGui. Part of `conjure_shared`; ships in every
build.

U0 holds the skeleton: the log category and the ImGui-free OpenType reader and font check, moved out of the editor
kit (3.5), which the kit's typography and code ligatures now use. U1 adds kerning to the reader (GPOS pair
adjustment, else the legacy `kern` table; 12.1.5) and the font document (`.font.json`, 12.1.2): its strict parser,
which names the JSON pointer and line of every failure, and its canonical writer. The font importers, the glyph
sources of the three render modes, fallback chains, line breaking and `measure()` follow in U1-U3 (27).

## Public headers (`conjure/text/`)

| Header | Main types |
|---|---|
| `log_category.h` | `LOG_TEXT` |
| `byte_reader.h` | `in_range`, `read_u8`, `read_u16`, `read_i16`, `read_u32` (big-endian, 0 outside the data), `opentype_tag` |
| `opentype_font.h` | `opentype_font` (an sfnt font that owns its bytes: table directory, glyph count, `face_metrics`, advances, the character map stb_truetype selects, `kerning(left, right)`, `kerning_pairs(glyphs)`), `glyph_kerning`, `format4_glyph`, `format12_glyph`, `read_face_metrics`, `font_table`, `NO_GLYPH`, `MIN_UNITS_PER_EM`, `MAX_UNITS_PER_EM`, `MAX_KERNING_SUBTABLES` |
| `font_document.h` | `font_document` and its parts (`font_faces`, `font_licence`, `font_render_settings`, `font_glyphs`, `font_atlas`), `parse_font_document`, `write_font_document`, `font_diagnostic`, `format_diagnostic`, the `font_error` category (`text.font`), `font_render_mode`, `font_hinting`, `font_glyph_set`, `glyph_set_ranges`, `font_licence_type`, `display_name` |
| `font_check.h` | `check_font_data(data, characters)`, `character_range`: the check a file passes before a rasteriser reads it, computing the glyph of every named character as stb_truetype does |

Private files: `opentype_font.cpp`, `font_check.cpp`, `font_document.cpp`, `log_category.cpp`.

## Threading model

Free functions and value types: no shared state, so any thread may call them on its own data. An `opentype_font` is
movable, not copyable, and read-only after `parse()`, so its `kerning()` may be called from any thread.

## Dependencies

`conjure::core`, `conjure::assets`; yyjson privately (`conjure::thirdparty::yyjson`): the font document's parser reads
it directly because `core::json` keeps no source positions and every diagnostic names a line. `conjure::ui` and the
editor kit (`conjure_editor_kit`) depend on it.

## Testing

`tests/text/` (`conjure_text_tests`), one file per public header; the fonts are built by hand
(`conjure/testing/truetype_builder.h`), so no case needs a downloaded font. The kit's cases for its baked characters
and the bundled fonts stay in `tests/editor/kit/text/`.

```
python tools/build.py --target conjure_text_tests
ctest --test-dir <build dir> -R "^text\."
```
