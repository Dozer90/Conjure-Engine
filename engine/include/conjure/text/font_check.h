#pragma once

#include "conjure/core/api.h"
#include "conjure/core/result.h"

#include <cstddef>
#include <span>

// The check a font file passes before a rasteriser reads it (docs/design/19_ui_system.md 3.1; moved from the editor
// kit's font loader, 04b_editor_widget_kit.md 3.16.2). ImGui's rasteriser (stb_truetype) asserts on data it cannot
// read and reads unchecked offsets, so a file is refused, with a sentence saying why, when it is not a font, is
// truncated, is a collection, has CFF outlines (stb_truetype walks CFF data without bounds, so only TrueType outlines
// are read), or has no Unicode character map of format 4 or 12.
//
// The check reads tables as the rasteriser finds them (a directory record at offset 0 is a missing table), covers the
// table directory, the tables the rasteriser reads at load (the em within the 16 to 16384 units OpenType allows), and
// the glyph locations of every glyph: each lies inside the glyph table, in order, and each glyph that is not empty
// holds at least its 10-byte header, so the glyph box the rasteriser reads for any glyph id below the glyph count lies
// inside the file. It computes the glyph of every character the caller names the way the rasteriser does
// (opentype_font.h's format4_glyph and format12_glyph): every read stays inside the character map, every glyph id is
// below the glyph count, and some printable ASCII character among them has a glyph. It does not read glyph outlines
// (contours, points, composite components), so it cannot vouch for rasterising every glyph of a file that passes.

namespace conjure::text {

    /// <summary>
    /// An inclusive range of characters.
    /// </summary>
    struct character_range {
        char32_t first = 0;
        char32_t last = 0;
    };

    /// <summary>
    /// Checks that a rasteriser can load the data and give every character of the ranges a glyph without reading
    /// outside it (see the header comment); INVALID_ARGUMENT with a sentence saying what is wrong otherwise. The ranges
    /// should hold some printable ASCII, which the check requires a glyph for.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<void> check_font_data(
      std::span<const std::byte> data,
      std::span<const character_range> characters
    );
}
