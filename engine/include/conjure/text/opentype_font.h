#pragma once

#include "conjure/core/api.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <cstddef>
#include <span>
#include <utility>
#include <vector>

// An OpenType (sfnt) font as the engine reads it (docs/design/19_ui_system.md 3.1; moved from the editor kit's code
// ligatures, 04b_editor_widget_kit.md 3.16.2): the table directory, the glyph count, the vertical metrics ImGui's
// rasteriser scales by, the horizontal advances, and the character map. Written from the public OpenType
// specification; no other engine's code. ImGui-free.
//
// The character map is the subtable stb_truetype (ImGui's rasteriser) selects, the last Unicode record of the table
// (Windows Unicode BMP or full repertoire, or any Unicode platform record), and a character's glyph is computed the
// way stb_truetype computes it (format4_glyph, format12_glyph, which the font check shares, font_check.h), so a
// character maps to the glyph ImGui draws for it, even where stb_truetype departs from the specification; formats 4
// and 12 are read, as the font check requires. Every read is bounds-checked: parse() refuses data whose directory,
// required tables or character map do not fit, and a lookup that would leave the character map gives glyph 0.

namespace conjure::text {

    /// <summary>
    /// A glyph id no font has: glyph counts stop at 65535, so ids stop at 65534. The kit maps characters outside its
    /// baked ranges to it, so no substitution rule ever matches them.
    /// </summary>
    inline constexpr u16 NO_GLYPH = 0xFFFF;

    /// <summary>
    /// The range OpenType allows for head.unitsPerEm. A smaller em would make one font unit many pixels, so an
    /// outline box could grow past what any atlas holds; both readers refuse a font outside it.
    /// </summary>
    inline constexpr u16 MIN_UNITS_PER_EM = 16;
    inline constexpr u16 MAX_UNITS_PER_EM = 16384;

    /// <summary>
    /// The glyph a format 4 character map subtable (at 'subtable' inside 'table', the cmap table) gives a character,
    /// computed the way stb_truetype's stbtt_FindGlyphIndex computes it: its binary search driven by the header's
    /// searchRange, entrySelector and rangeShift, whatever their values, then the segment it lands on, and a glyph
    /// read from glyphIdArray taken as it is (stb_truetype adds no idDelta to it, unlike the specification). 0 for an
    /// unmapped character. False when a read it takes would leave the table ('outGlyph' is then 0).
    /// </summary>
    [[nodiscard]] CONJURE_API bool format4_glyph(
      std::span<const std::byte> table,
      u64 subtable,
      char32_t character,
      u16 &outGlyph
    ) noexcept;

    /// <summary>
    /// The glyph a format 12 character map subtable gives a character, found the way stbtt_FindGlyphIndex finds it
    /// (a binary search over the groups, whatever their order) and computed in its 32 bits; 0 for an unmapped
    /// character. The caller has checked that the 'groupCount' groups lie in the table.
    /// </summary>
    [[nodiscard]] CONJURE_API u32 format12_glyph(
      std::span<const std::byte> table,
      u64 subtable,
      u64 groupCount,
      char32_t character
    ) noexcept;

    /// <summary>
    /// Where one table lies in the font data.
    /// </summary>
    struct font_table {
        u32 offset = 0;
        u32 length = 0;
    };

    /// <summary>
    /// The vertical metrics stb_truetype scales a font by (hhea ascender and descender) and the em: a font baked at
    /// ImGui size S has S pixels from ascender to descender, so an em of E pixels needs S = E * line_ratio().
    /// </summary>
    struct CONJURE_API face_metrics {
        u16 unitsPerEm = 0;
        i16 ascender = 0;
        i16 descender = 0;

        /// <summary>
        /// (ascender - descender) / unitsPerEm: the face's ImGui size per pixel of em; 0 for unusable metrics.
        /// </summary>
        [[nodiscard]] f32 line_ratio() const noexcept;
    };

    /// <summary>
    /// The head and hhea metrics of a font file; INVALID_ARGUMENT when the tables are missing or too short, the em is
    /// outside MIN_UNITS_PER_EM to MAX_UNITS_PER_EM, or the line height is 0.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<face_metrics> read_face_metrics(std::span<const std::byte> data);

    /// <summary>
    /// A parsed font that owns its bytes. Movable, not copyable.
    /// </summary>
    class CONJURE_API opentype_font {
        private:
            std::vector<std::byte> mData = {};
            std::vector<std::pair<u32, font_table>> mTables = {};   // tag -> table, in directory order
            face_metrics mMetrics = {};
            font_table mCharacterMapTable = {};                     // the cmap table
            u32 mCharacterMap = 0;                                  // the selected subtable, from the table start
            u16 mCharacterMapFormat = 0;                            // 4 or 12
            u16 mGlyphCount = 0;
            u16 mLongMetrics = 0;                                   // hhea numberOfHMetrics
            u32 mHorizontalMetrics = 0;                             // hmtx offset

        public:
            opentype_font();
            ~opentype_font();

            opentype_font(const opentype_font &) = delete;
            opentype_font &operator=(const opentype_font &) = delete;

            opentype_font(opentype_font &&) noexcept = default;
            opentype_font &operator=(opentype_font &&) noexcept = default;

        public:
            /// <summary>
            /// Parses font data: INVALID_ARGUMENT with a sentence saying what is wrong when it is not a single sfnt
            /// font (collections are refused), its directory or a table lies outside it, head, hhea, hmtx, maxp or
            /// cmap is missing or short, or it has no Unicode character map of format 4 or 12 that fits.
            /// </summary>
            [[nodiscard]] static core::result<opentype_font> parse(std::vector<std::byte> data);

            [[nodiscard]] std::span<const std::byte> data() const noexcept {
                return mData;
            }

            [[nodiscard]] u16 glyph_count() const noexcept {
                return mGlyphCount;
            }

            [[nodiscard]] const face_metrics &metrics() const noexcept {
                return mMetrics;
            }

            /// <summary>
            /// The bytes of a table; empty when the font has none.
            /// </summary>
            [[nodiscard]] std::span<const std::byte> table(u32 tag) const noexcept;

            /// <summary>
            /// The glyph the character map gives a character, as stb_truetype computes it (see the header comment);
            /// 0 (.notdef) when it maps none, maps one the font does not have, or the lookup would leave the map.
            /// </summary>
            [[nodiscard]] u16 glyph_for(char32_t character) const noexcept;

            /// <summary>
            /// The advance width of a glyph in font units (hmtx); 0 for a glyph the font does not have.
            /// </summary>
            [[nodiscard]] u16 advance(u16 glyph) const noexcept;
    };
}
