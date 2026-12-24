#pragma once

#include "conjure/text/opentype_font.h"

#include "conjure/core/api.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <cstddef>
#include <span>

// The check a font file passes before a rasteriser reads it (docs/design/19_ui_system.md 3.1; moved from the editor
// kit's font loader, 04b_editor_widget_kit.md 3.16.2). ImGui's rasteriser (stb_truetype) asserts on data it cannot
// read and reads unchecked offsets, so a file is refused, with a sentence saying why, when it is not a font, is
// truncated, is a collection, has CFF outlines (stb_truetype walks CFF data without bounds, so only TrueType outlines
// are read), or has no Unicode character map of format 4 or 12.
//
// The font importers pass font_outlines::TRUE_TYPE_OR_CFF: FreeType, which draws a game's text, reads CFF outlines
// within their table (12.1.6). It takes the kind of outlines from the file's first four bytes, so an "OTTO" file is
// checked for a 'CFF ' table and any other for 'glyf'. Of the CFF table the check reads the header, the four indexes
// after it and the top dictionary, up to the index of outlines, which must hold one for every glyph. A file with a
// 'CFF2' table is refused, also beside a 'CFF ' one: FreeType would read the CFF2 outlines.
//
// The check reads tables as the rasteriser finds them (a directory record at offset 0 is a missing table), covers the
// table directory, the tables the rasteriser reads at load (the em within the 16 to 16384 units OpenType allows), and
// the glyph locations of every glyph: each lies inside the glyph table, in order, and each glyph that is not empty
// holds at least its 10-byte header, so the glyph box the rasteriser reads for any glyph id below the glyph count lies
// inside the file. It computes the glyph of every character the caller names (opentype_font.h's format4_glyph and
// format12_glyph) the way the rasteriser does, or, for a caller that hands its rasteriser glyph ids as the font
// importers do, the way OpenType defines (character_map_rule): every read stays inside the character map, every glyph
// id is below the glyph count, and some printable ASCII character among them has a glyph.
//
// Rasterisers load each component of a composite glyph as often as it is named, so a font of a kilobyte whose glyphs
// each name the next one twice would keep them busy for hours. The check follows the components of every composite
// glyph and refuses one that contains itself, nests deeper than MAX_COMPOSITE_DEPTH, expands to more than
// MAX_COMPOSITE_COMPONENTS or is cut short. It reads a component as OpenType and FreeType do; stb_truetype asserts on
// one that is placed by matching points. It reads no other outline data (contours, points), so it cannot vouch for
// rasterising every glyph of a file that passes. It allocates only for a font with composite glyphs, eight bytes a
// glyph while it runs, and for the message of a refusal.

namespace conjure::text {

    /// <summary>
    /// The most components a composite glyph may expand to, each counted as often as it is drawn, and how deep
    /// composite glyphs may nest. The fonts people use stay below ten and four.
    /// </summary>
    inline constexpr u32 MAX_COMPOSITE_COMPONENTS = 65536;
    inline constexpr u32 MAX_COMPOSITE_DEPTH = 16;

    /// <summary>
    /// An inclusive range of characters.
    /// </summary>
    struct character_range {
        char32_t first = 0;
        char32_t last = 0;
    };

    /// <summary>
    /// The outlines the caller's rasteriser reads.
    /// </summary>
    enum class font_outlines : u8 {
        TRUE_TYPE = 0,      // 'glyf' only: stb_truetype
        TRUE_TYPE_OR_CFF    // also the 'CFF ' table of an OpenType .otf: FreeType
    };

    /// <summary>
    /// Checks that a rasteriser can load the data and give every character of the ranges a glyph without reading
    /// outside it (see the header comment); INVALID_ARGUMENT with a sentence saying what is wrong otherwise. The ranges
    /// should hold some printable ASCII, which the check requires a glyph for. 'rule' is how the caller gets its
    /// characters' glyphs: the one it gives opentype_font::parse, or the default where the rasteriser maps them itself.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<void> check_font_data(
      std::span<const std::byte> data,
      std::span<const character_range> characters,
      font_outlines outlines = font_outlines::TRUE_TYPE,
      character_map_rule rule = character_map_rule::STB_TRUETYPE
    );
}
