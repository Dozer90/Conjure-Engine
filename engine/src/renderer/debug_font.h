#pragma once

#include "conjure/core/types.h"

#include <span>
#include <string_view>

// The built-in stroke font of debug text (wave 3 GAP-CSHARP 2.5): every printable ASCII glyph (0x20 to 0x7E) as
// line segments on a 4 x 6 cell, authored in this repository, so debug_draw::text draws through the debug line
// pass with no font asset, texture, shader or licence. Lowercase letters share the uppercase strokes; any other
// code point draws '?'. The units are cell units: x from 0 to DEBUG_FONT_CELL_WIDTH, y from -DEBUG_FONT_DESCENDER
// to DEBUG_FONT_CELL_HEIGHT with the baseline at 0. Private to the renderer.

namespace conjure::renderer {

    inline constexpr i32 DEBUG_FONT_CELL_WIDTH = 4;
    inline constexpr i32 DEBUG_FONT_CELL_HEIGHT = 6;    // the cap height, above the baseline
    inline constexpr i32 DEBUG_FONT_DESCENDER = 2;      // rows below the baseline a glyph may reach
    inline constexpr i32 DEBUG_FONT_ADVANCE = 5;        // from one glyph's origin to the next one's
    inline constexpr i32 DEBUG_FONT_LINE_HEIGHT = 9;    // from one baseline to the next line's

    /// <summary>
    /// The code point next_utf8_code_point yields for a malformed sequence (U+FFFD REPLACEMENT CHARACTER).
    /// </summary>
    inline constexpr char32_t INVALID_CODE_POINT = 0xFFFD;

    /// <summary>
    /// One stroke of a glyph from (from_x, from_y) to (to_x, to_y) in cell units. Each end is one byte: x in the
    /// high nibble, y + DEBUG_FONT_DESCENDER in the low nibble.
    /// </summary>
    struct debug_glyph_segment {
        u8 from = 0;
        u8 to = 0;

        [[nodiscard]] constexpr i32 from_x() const noexcept {
            return static_cast<i32>(from >> 4);
        }

        [[nodiscard]] constexpr i32 from_y() const noexcept {
            return static_cast<i32>(from & 0x0Fu) - DEBUG_FONT_DESCENDER;
        }

        [[nodiscard]] constexpr i32 to_x() const noexcept {
            return static_cast<i32>(to >> 4);
        }

        [[nodiscard]] constexpr i32 to_y() const noexcept {
            return static_cast<i32>(to & 0x0Fu) - DEBUG_FONT_DESCENDER;
        }

        [[nodiscard]] constexpr bool operator==(const debug_glyph_segment &other) const noexcept = default;
    };

    static_assert(sizeof(debug_glyph_segment) == 2, "a segment is two nibble pairs");

    /// <summary>
    /// The strokes of a code point: the glyph of a printable ASCII character (0x20 to 0x7E; a lowercase letter
    /// gives its uppercase strokes, the space none), and the strokes of '?' for every other code point, the
    /// control characters and INVALID_CODE_POINT included. The span refers to static storage.
    /// </summary>
    [[nodiscard]] std::span<const debug_glyph_segment> debug_glyph(char32_t codePoint) noexcept;

    /// <summary>
    /// Decodes the UTF-8 code point that starts at 'offset' in 'utf8' and moves 'offset' past it. A malformed
    /// sequence (a continuation byte where a sequence starts, a sequence cut short by the end of the text or by a
    /// byte that does not continue it, an overlong form, a surrogate, a value above U+10FFFF, or a byte that never
    /// occurs in UTF-8) yields INVALID_CODE_POINT and moves 'offset' by one byte only, so the decoding resumes at
    /// the next byte. At or past the end it yields INVALID_CODE_POINT and leaves 'offset' at the end.
    /// </summary>
    [[nodiscard]] char32_t next_utf8_code_point(std::string_view utf8, usize &offset) noexcept;

    /// <summary>
    /// The length of the longest prefix of 'utf8' that is at most 'maxBytes' long and does not end inside a
    /// multi-byte sequence: 'maxBytes' moved back over continuation bytes (at most three) to the start of the
    /// sequence it would cut. utf8.size() when the text already fits.
    /// </summary>
    [[nodiscard]] usize utf8_prefix_length(std::string_view utf8, usize maxBytes) noexcept;
}
