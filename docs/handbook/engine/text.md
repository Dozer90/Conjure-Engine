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
The text module will hold fonts and text for the game UI and, later, world text. It now holds the ImGui-free OpenType reader and the font check, moved out of the editor kit, which the kit's typography and code ligatures use. It depends on core and assets, links no FreeType and no ImGui, and ships in every build.
<!-- doc-content:purpose:end -->

## Dependency Graph

![Text module dependencies](../../assets/diagrams/engine-text-dependencies.svg)

## Headers

| File | Description | Provides |
|---|---|---|
| [byte_reader.h](text/byte-reader.md) | Big-endian reads from font data (moved from the editor kit&#x27;s text code). |  |
| [font_check.h](text/font-check.md) | The check a font file passes before a rasteriser reads it (moved from the editor kit&#x27;s font loader). | [`character_range`](text/font-check/character-range.md) |
| [log_category.h](text/log-category.md) | Declarations for <code><a href="core/log/log-category.html">log_category</a>.h</code>. |  |
| [opentype_font.h](text/opentype-font.md) | A parsed font that owns its bytes. | [`face_metrics`](text/opentype-font/face-metrics.md)<br>[`font_table`](text/opentype-font/font-table.md)<br>[`opentype_font`](text/opentype-font/opentype-font.md) |

## Breakdown

<!-- doc-content:breakdown:start -->
Today the module holds its first pieces: the log category, the big-endian byte reader, the OpenType reader and the font check. The font document and its importers, the glyph sources of the three render modes, fallback chains, line breaking and measuring follow with the UI system.
<!-- doc-content:breakdown:end -->

## Threading Model

<!-- doc-content:threading:start -->
Free functions and value types: no shared state, so any thread may call them on its own data. An `opentype_font` is movable, not copyable, and read-only after `parse()`.
<!-- doc-content:threading:end -->

## Extension Points

<!-- doc-content:extensions:start -->
None yet.
<!-- doc-content:extensions:end -->

## Testing

<!-- doc-content:testing:start -->
`tests/text/` builds `conjure_text_tests` (the byte reader, the OpenType reader, the font check and the log category).
<!-- doc-content:testing:end -->
