[Engine](../../../engine.md) → [Text](../../text.md)

# Text
<!-- doc-template:guide-index -->

<!-- doc-content:purpose:start -->
The text module holds fonts and text for the game UI: the font document a game's font is written in, its importers and
cooked family with its fallback fonts, layout in lines with kerning, wrapping and overflow, and the glyph images. Those
come from the DYNAMIC glyph pool that FreeType fills at the size text is drawn, or, for a RASTER or SDF family, from
pages baked at import. Underneath sit the ImGui-free OpenType reader and the font check, which the editor's typography
also uses. Everything lives in `namespace conjure::text`. The UI module lays labels out and draws them through it; world
text comes later.

| Page | Covers | Headers |
|---|---|---|
| this page | the guides, and the OpenType reader, the font check and the module's log category | `conjure/text/opentype_font.h`, `conjure/text/font_check.h`, `conjure/text/byte_reader.h`, `conjure/text/log_category.h` |
| [Fonts and import](fonts-and-import.md) | the font document, its strict parser and canonical writer, kerning, the three asset types and importers, baking RASTER and SDF families and their pages, the cooked payload and the export inspector | `font_document.h`, `glyph_atlas.h`, `opentype_font.h`, `register.h`, `text_layout.h` |
| [Laying out text](laying-out-text.md) | `font_family`, the tofu family, fallback chains, lines, wrapping and overflow, and the layout cache | `text_layout.h` |
| [The glyph pool](glyph-pool.md) | the DYNAMIC glyph pool: one frame, pages, eviction and growth, rasterising ahead, the budget, subpixel phases, settings and reloads | `glyph_pool.h` |
| [The FreeType rasteriser](freetype-rasteriser.md) | the `conjure_freetype` runtime component, its C boundary, the identity check and how the engine loads it | `register.h` |
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
## At a glance

| You want to... | Use |
|---|---|
| Read or write a font document | `parse_font_document()` and `write_font_document()` from `conjure/text/font_document.h` ([Fonts and import](fonts-and-import.md)) |
| Register the font asset types and importers | `register_asset_types()` from `conjure/text/register.h` |
| Hold a font in a component or a script | `font_ref` from `conjure/text/text_layout.h` |
| Measure or lay out text | `measure()` and `layout()` with a `layout_cache` ([Laying out text](laying-out-text.md)) |
| Draw RASTER and SDF glyphs | `glyph_atlas` from `conjure/text/glyph_atlas.h` ([The baked pages](fonts-and-import.md#the-baked-pages)) |
| Draw DYNAMIC glyphs | `glyph_pool` from `conjure/text/glyph_pool.h` ([The glyph pool](glyph-pool.md)) |
| Install the FreeType rasteriser | `install_freetype_component()` ([The FreeType rasteriser](freetype-rasteriser.md)) |
| Check a font file before a rasteriser reads it | `check_font_data(data, characters, outlines, rule)` from `conjure/text/font_check.h`; name the outlines your rasteriser reads and how it maps characters |
| Read a font's table directory, metrics, advances, character map and kerning | `opentype_font` from `conjure/text/opentype_font.h`; `parse(data, rule)` takes the same rule as the check |
| Read big-endian numbers from font data without reading past it | `read_u16`, `read_u32` and `in_range` from `conjure/text/byte_reader.h` |
| Filter the module's log lines | `LOG_TEXT` from `conjure/text/log_category.h` |
<!-- doc-content:body:end -->
