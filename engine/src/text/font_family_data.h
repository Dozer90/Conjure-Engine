#pragma once

#include "conjure/text/font_document.h"

#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <cstddef>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

// The cooked payload of a font document (asset type "conjure.text.font"; docs/design/19_ui_system.md 12.1.5,
// 12.1.10): what text_layout.h's font_family shares. The importer writes it, the loader reads it, the export inspector
// reads its head. Every number is little-endian, written field by field:
//
//   "CJFF", u32 FONT_PAYLOAD_VERSION
//   u8 mode, u8 hinting, u8 licence type, u8 0, u32 subpixelBelowPx
//   u16 unitsPerEm, i16 ascender, i16 descender, i16 lineGap           (hhea, font units)
//   string familyName, string copyright, string notice, string licenceText (u32 byte count + UTF-8 bytes each)
//   -- the head ends here --
//   u32 n, n x (u32 code point, u16 glyph)                              ascending code points, glyph not 0
//   u32 n, n x u16 advance                                              by glyph id, every glyph of the face
//   u32 n, n x (u16 left, u16 right, i16 value)                         ascending (left, right), value not 0
//   u32 n, n bytes                                                      the face's font program
//
// Metrics are read from these tables only; the font program is there for the rasteriser (12.1.5).

namespace conjure::text::detail {

    inline constexpr u32 FONT_PAYLOAD_VERSION = 1;

    /// <summary>
    /// The payload's head: everything but the tables and the font program.
    /// </summary>
    struct font_family_head {
        font_render_mode mode = font_render_mode::DYNAMIC;
        font_hinting hinting = font_hinting::LIGHT;
        font_licence_type licenceType = font_licence_type::UNDECLARED;
        u32 subpixelBelowPx = DEFAULT_SUBPIXEL_BELOW_PX;
        u16 unitsPerEm = 0;
        i16 ascender = 0;
        i16 descender = 0;
        i16 lineGap = 0;
        std::string familyName = {};
        std::string copyright = {};
        std::string notice = {};
        std::string licenceText = {};

        [[nodiscard]] bool operator==(const font_family_head &) const = default;
    };

    /// <summary>
    /// A kerning pair, font units.
    /// </summary>
    struct font_kerning_pair {
        u16 left = 0;
        u16 right = 0;
        i16 value = 0;

        [[nodiscard]] bool operator==(const font_kerning_pair &) const = default;
    };

    /// <summary>
    /// A decoded payload. 'identity' is stamped by the loader (next_font_family_identity); it is not part of the bytes.
    /// </summary>
    struct font_family_data {
        u64 identity = 0;
        font_family_head head = {};
        std::vector<std::pair<char32_t, u16>> characters = {};
        std::vector<u16> advances = {};
        std::vector<font_kerning_pair> kerning = {};
        std::vector<std::byte> program = {};
    };

    /// <summary>
    /// A number no payload of this process had before (1, 2, ...); any thread.
    /// </summary>
    [[nodiscard]] u64 next_font_family_identity() noexcept;

    /// <summary>
    /// The payload bytes of a family (its identity is not written).
    /// </summary>
    [[nodiscard]] std::vector<std::byte> encode_font_family(const font_family_data &data);

    /// <summary>
    /// Reads a whole payload; PARSE_FAILURE naming what is wrong for bytes encode_font_family did not write (wrong
    /// magic or version, a value outside its enumeration, tables out of order, a glyph past the advance table, text
    /// that is not UTF-8, bytes left over).
    /// </summary>
    [[nodiscard]] core::result<font_family_data> decode_font_family(std::span<const std::byte> payload);

    /// <summary>
    /// Reads only the head (the export inspector's read); errors as decode_font_family.
    /// </summary>
    [[nodiscard]] core::result<font_family_head> decode_font_family_head(std::span<const std::byte> payload);
}
