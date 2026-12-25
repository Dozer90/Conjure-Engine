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
// (Windows Unicode BMP or full repertoire, or any Unicode platform record); formats 4 and 12 are read, as the font
// check requires. Who draws decides how a format 4 map is read (character_map_rule). The editor's kit draws with
// stb_truetype, so there a character maps to the glyph ImGui draws for it, even where stb_truetype departs from the
// specification. A game's text hands FreeType glyph ids, so the font importers read the map as OpenType defines it. The
// font check shares both ways (format4_glyph, format12_glyph; font_check.h). Every read is bounds-checked: parse()
// refuses data whose directory, required tables or character map do not fit, and a lookup that would leave the
// character map gives glyph 0.
//
// Kerning (docs/design/19_ui_system.md 12.1.5): neither stb_truetype nor FreeType reads it fully, so the reader does.
// A font whose GPOS table has a 'kern' feature with lookups kerns through the pair adjustment lookups (type 2,
// formats 1 and 2) that feature lists, extension lookups (type 9) included. The feature is read from the default
// language system of the latn script, else of DFLT (a shaping engine tries the Latin text's own script first), the
// first of them that lists 'kern' lookups. The lookups apply in lookup-list order: within one lookup the first
// subtable that applies to the pair wins, and the lookups' adjustments add up. A font without that feature kerns
// through the first horizontal format 0 subtable of its legacy 'kern' table. Only the first glyph's XAdvance is read
// (horizontal left-to-right text); other lookup types in the feature and subtable formats the specification does
// not define are skipped. parse() checks every structure a kerning query reads and refuses a font whose kerning
// tables do not fit, so a query never leaves the data.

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
    /// How a format 4 character map is read. The two agree on a map whose search fields are right and whose
    /// glyphIdArray segments have an idDelta of 0, as most fonts' are.
    /// </summary>
    enum class character_map_rule : u8 {
        STB_TRUETYPE = 0,   // as ImGui's rasteriser reads it, for text that ImGui draws
        OPENTYPE            // as the specification defines it, for text whose glyph ids the engine chooses
    };

    /// <summary>
    /// Whether parse() reads a font's kerning.
    /// </summary>
    enum class kerning_tables : u8 {
        READ = 0,           // and refuses a font whose kerning is damaged
        SKIP                // for text drawn without kerning: kerning() is 0, whatever the tables hold
    };

    /// <summary>
    /// The glyph a format 4 character map subtable (at 'subtable' inside 'table', the cmap table) gives a character.
    /// STB_TRUETYPE computes it the way stb_truetype's stbtt_FindGlyphIndex does: a binary search driven by the
    /// header's searchRange, entrySelector and rangeShift, whatever their values, then the segment it lands on, and a
    /// glyph read from glyphIdArray taken as it is. OPENTYPE searches the segments by their count for the first that
    /// ends at or after the character, whatever those three fields say, and adds the segment's idDelta, modulo 65536,
    /// to a glyphIdArray entry other than 0. 0 for an unmapped character. False when a read it takes would leave the
    /// table ('outGlyph' is then 0).
    /// </summary>
    [[nodiscard]] CONJURE_API bool format4_glyph(
      std::span<const std::byte> table,
      u64 subtable,
      char32_t character,
      u16 &outGlyph,
      character_map_rule rule = character_map_rule::STB_TRUETYPE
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
    /// The most subtables the lookups of the GPOS 'kern' feature may list, those the reader skips included. A font
    /// listing more is refused, so the work of the parse and of a kerning query stays bounded whatever a hostile file's
    /// offsets alias (Inter 4.1 needs a few dozen).
    /// </summary>
    inline constexpr u32 MAX_KERNING_SUBTABLES = 4096;

    /// <summary>
    /// The most subtable reads opentype_font::kerning_pairs makes: the pair adjustment subtables times the ordered
    /// pairs of the glyphs it is given. That is 256 subtables for 1024 glyphs, several times what a large family needs
    /// and a few seconds at worst.
    /// </summary>
    inline constexpr u64 MAX_KERNING_READS = u64{1} << 28;

    /// <summary>
    /// The kerning of one ordered glyph pair, in font units: what opentype_font::kerning gives 'left' then 'right'.
    /// </summary>
    struct glyph_kerning {
        u16 left = 0;
        u16 right = 0;
        i16 value = 0;

        [[nodiscard]] bool operator==(const glyph_kerning &) const = default;
    };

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
            character_map_rule mCharacterMapRule = character_map_rule::STB_TRUETYPE;
            u16 mGlyphCount = 0;
            u16 mLongMetrics = 0;                                   // hhea numberOfHMetrics
            u32 mHorizontalMetrics = 0;                             // hmtx offset
            // The GPOS pair adjustment subtables the 'kern' feature reaches, in lookup-list order: each one's offset
            // in the font data and its lookup's index.
            std::vector<std::pair<u32, u16>> mKerningSubtables = {};
            bool mGposKerning = false;                              // GPOS has a 'kern' feature with lookups
            u32 mKernPairs = 0;                                     // the legacy format 0 pairs' offset
            u32 mKernPairCount = 0;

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
            /// cmap is missing or short, or it has no Unicode character map of format 4 or 12 that fits. 'rule' is how
            /// glyph_for() and characters() read a format 4 map. With 'kerning' READ, damaged kerning is refused too.
            /// </summary>
            [[nodiscard]] static core::result<opentype_font> parse(
              std::vector<std::byte> data,
              character_map_rule rule = character_map_rule::STB_TRUETYPE,
              kerning_tables kerning = kerning_tables::READ
            );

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
            /// The glyph the character map gives a character, by the rule parse() was given (see the header comment);
            /// 0 (.notdef) when it maps none, maps one the font does not have, or the lookup would leave the map.
            /// </summary>
            [[nodiscard]] u16 glyph_for(char32_t character) const noexcept;

            /// <summary>
            /// Every character of the character map's segments or groups that glyph_for() gives a glyph other than 0,
            /// ascending, with that glyph.
            /// </summary>
            [[nodiscard]] std::vector<std::pair<char32_t, u16>> characters() const;

            /// <summary>
            /// The advance width of a glyph in font units (hmtx); 0 for a glyph the font does not have.
            /// </summary>
            [[nodiscard]] u16 advance(u16 glyph) const noexcept;

            /// <summary>
            /// True when the font kerns: its GPOS table has a 'kern' feature with lookups, or its 'kern' table a
            /// horizontal format 0 subtable with pairs (see the header comment).
            /// </summary>
            [[nodiscard]] bool has_kerning() const noexcept;

            /// <summary>
            /// The kerning between two glyphs, in font units, added to the left glyph's advance when 'right' follows
            /// it (see the header comment for the source); 0 when the font does not kern the pair. Saturates at the
            /// i16 range.
            /// </summary>
            [[nodiscard]] i16 kerning(u16 left, u16 right) const noexcept;

            /// <summary>
            /// The kerning of every ordered pair of 'glyphs' that kerning() does not give 0, exactly as it gives it:
            /// left glyphs in list order, and for each the right glyphs in list order. It reads each GPOS pair
            /// adjustment subtable's coverage and classes once per glyph, where a kerning() call per pair reads them
            /// again for every pair, so an importer fills a whole glyph set's kerning with it. OUT_OF_RANGE, with a
            /// sentence saying why, when that would take more than MAX_KERNING_READS.
            /// </summary>
            [[nodiscard]] core::result<std::vector<glyph_kerning>> kerning_pairs(std::span<const u16> glyphs) const;

        private:
            [[nodiscard]] core::result<void> parse_gpos_kerning();
            [[nodiscard]] core::result<void> parse_kern_table();
            [[nodiscard]] bool pair_adjustment(u32 subtable, u16 left, u16 right, i32 &outValue) const noexcept;
    };
}
