[Engine](../../../engine.md) → [Text](../../text.md)

# Text
<!-- doc-template:guide-index -->

<!-- doc-content:purpose:start -->
The text module will hold fonts and text for the game UI and, later, world text. Everything lives in
`namespace conjure::text`. Today it holds the ImGui-free OpenType reader and the font check, which the editor's
typography already uses; the font asset, the glyph sources, line breaking and measuring follow with the UI
system.

| Page | Covers | Headers |
|---|---|---|
| this page | the OpenType reader, the font check and the module's log category | `conjure/text/opentype_font.h`, `conjure/text/font_check.h`, `conjure/text/byte_reader.h`, `conjure/text/log_category.h` |
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
## At a glance

| You want to... | Use |
|---|---|
| Check a font file before a rasteriser reads it | `check_font_data(data, characters)` from `conjure/text/font_check.h` |
| Read a font's table directory, metrics, advances and character map | `opentype_font` from `conjure/text/opentype_font.h` |
| Read big-endian numbers from font data without reading past it | `read_u16`, `read_u32` and `in_range` from `conjure/text/byte_reader.h` |
| Filter the module's log lines | `LOG_TEXT` from `conjure/text/log_category.h` |
<!-- doc-content:body:end -->
