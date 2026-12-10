#include "conjure/text/font_check.h"

#include "conjure/text/byte_reader.h"
#include "conjure/text/opentype_font.h"

#include <format>
#include <string>
#include <string_view>
#include <utility>

namespace conjure::text {

    namespace {
        /*-------------------------------------------------------------------*/
        // Reading the font file (big-endian, every read bounds-checked)

        constexpr u32 SFNT_TRUE_TYPE = 0x00010000u;
        constexpr u32 SFNT_APPLE_TRUE_TYPE = opentype_tag("true");
        constexpr u32 SFNT_OPEN_TYPE_CFF = opentype_tag("OTTO");
        constexpr u32 SFNT_COLLECTION = opentype_tag("ttcf");
        constexpr u32 HEAD_MAGIC = 0x5F0F3CF5u;
        constexpr u64 TABLE_DIRECTORY_OFFSET = 12;
        constexpr u64 TABLE_RECORD_SIZE = 16;
        constexpr u16 PLATFORM_UNICODE = 0;
        constexpr u16 PLATFORM_MICROSOFT = 3;
        constexpr u16 MICROSOFT_UNICODE_BMP = 1;
        constexpr u16 MICROSOFT_UNICODE_FULL = 10;

        // A glyph's header: numberOfContours, then xMin, yMin, xMax and yMax (OpenType glyf).
        constexpr u64 GLYPH_HEADER_SIZE = 10;

        // The printable ASCII among the checked characters, of which a usable font must map at least one.
        constexpr char32_t FIRST_PRINTABLE_ASCII = 0x20;
        constexpr char32_t LAST_PRINTABLE_ASCII = 0x7E;

        struct table_range {
            u64 offset = 0;
            u64 length = 0;
            bool found = false;
        };

        [[nodiscard]] core::error unusable(std::string reason) {
            return core::error(core::error_code::INVALID_ARGUMENT, std::move(reason));
        }

        /// <summary>
        /// The table of that tag as the rasteriser finds it: the first record naming it, missing when that record's
        /// offset is 0 (stb_truetype reads offset 0 as "no table").
        /// </summary>
        [[nodiscard]] table_range find_table(std::span<const std::byte> data, u16 tableCount, u32 tag) noexcept {
            for (u64 index = 0; index < tableCount; ++index) {
                const u64 record = TABLE_DIRECTORY_OFFSET + index * TABLE_RECORD_SIZE;
                if (read_u32(data, record) == tag) {
                    const u32 offset = read_u32(data, record + 8);
                    return table_range{offset, read_u32(data, record + 12), offset != 0};
                }
            }
            return {};
        }

        /// <summary>
        /// Refuses a glyph id the rasteriser would be handed for a checked character and the font does not have:
        /// stb_truetype indexes the glyph locations and metrics with it unchecked.
        /// </summary>
        [[nodiscard]] core::result<void> check_glyph_id(char32_t character, u64 glyph, u16 glyphCount) {
            if (glyph < glyphCount) {
                return core::result<void>::success();
            }
            return unusable(std::format(
              "its character map gives U+{:04X} glyph {}, but it has {} glyphs",
              static_cast<u32>(character),
              glyph,
              glyphCount
            ));
        }

        /// <summary>
        /// Checks a format 4 subtable: every checked character maps to a glyph of the font, through reads inside the
        /// table, and some printable ASCII character maps to one that is not 0.
        /// </summary>
        [[nodiscard]] core::result<void> check_format4(
          std::span<const std::byte> table,
          u64 subtable,
          u16 glyphCount,
          std::span<const character_range> characters
        ) {
            if (!in_range(table, subtable, 14)) {
                return unusable("its character map is cut short");
            }
            const u64 segmentCountTimesTwo = read_u16(table, subtable + 6);
            const u64 segmentCount = segmentCountTimesTwo / 2;
            if (segmentCount == 0 || segmentCountTimesTwo % 2 != 0) {
                return unusable("its character map has no segments");
            }
            // endCode, reservedPad, startCode, idDelta and idRangeOffset follow the 14-byte header.
            if (!in_range(table, subtable + 14, segmentCount * 8 + 2)) {
                return unusable("its character map is cut short");
            }
            bool mapped = false;
            for (const character_range &range : characters) {
                for (char32_t character = range.first; character <= range.last; ++character) {
                    u16 glyph = 0;
                    if (!format4_glyph(table, subtable, character, glyph)) {
                        return unusable("its character map points outside itself");
                    }
                    CONJURE_TRY(check_glyph_id(character, glyph, glyphCount));
                    if (character >= FIRST_PRINTABLE_ASCII && character <= LAST_PRINTABLE_ASCII && glyph != 0) {
                        mapped = true;
                    }
                }
            }
            if (!mapped) {
                return unusable("it has no glyph for any printable ASCII character");
            }
            return core::result<void>::success();
        }

        /// <summary>
        /// Checks a format 12 subtable as check_format4 checks a format 4 one.
        /// </summary>
        [[nodiscard]] core::result<void> check_format12(
          std::span<const std::byte> table,
          u64 subtable,
          u16 glyphCount,
          std::span<const character_range> characters
        ) {
            if (!in_range(table, subtable, 16)) {
                return unusable("its character map is cut short");
            }
            const u64 groupCount = read_u32(table, subtable + 12);
            if (!in_range(table, subtable + 16, groupCount * 12)) {
                return unusable("its character map is cut short");
            }
            bool mapped = false;
            for (const character_range &range : characters) {
                for (char32_t character = range.first; character <= range.last; ++character) {
                    const u32 glyph = format12_glyph(table, subtable, groupCount, character);
                    CONJURE_TRY(check_glyph_id(character, glyph, glyphCount));
                    if (character >= FIRST_PRINTABLE_ASCII && character <= LAST_PRINTABLE_ASCII && glyph != 0) {
                        mapped = true;
                    }
                }
            }
            if (!mapped) {
                return unusable("it has no glyph for any printable ASCII character");
            }
            return core::result<void>::success();
        }

        /// <summary>
        /// The character map the rasteriser selects (the last Unicode subtable in the table's order: Microsoft BMP or
        /// full repertoire, or any Unicode platform record) and whether it maps printable ASCII.
        /// </summary>
        [[nodiscard]] core::result<void> check_character_map(
          std::span<const std::byte> table,
          u16 glyphCount,
          std::span<const character_range> characters
        ) {
            if (table.size() < 4) {
                return unusable("its character map is cut short");
            }
            const u64 recordCount = read_u16(table, 2);
            if (!in_range(table, 4, recordCount * 8)) {
                return unusable("its character map is cut short");
            }
            u64 subtable = 0;
            bool selected = false;
            for (u64 index = 0; index < recordCount; ++index) {
                const u64 record = 4 + index * 8;
                const u16 platform = read_u16(table, record);
                const u16 encoding = read_u16(table, record + 2);
                const bool microsoftUnicode = platform == PLATFORM_MICROSOFT &&
                  (encoding == MICROSOFT_UNICODE_BMP || encoding == MICROSOFT_UNICODE_FULL);
                if (microsoftUnicode || platform == PLATFORM_UNICODE) {
                    subtable = read_u32(table, record + 4);
                    selected = true;
                }
            }
            if (!selected) {
                return unusable("it has no Unicode character map");
            }
            if (!in_range(table, subtable, 4)) {
                return unusable("its character map points outside itself");
            }
            const u16 format = read_u16(table, subtable);
            if (format == 4) {
                return check_format4(table, subtable, glyphCount, characters);
            }
            if (format == 12) {
                return check_format12(table, subtable, glyphCount, characters);
            }
            return unusable(
              std::format("its Unicode character map has format {}; the editor reads formats 4 and 12", format)
            );
        }

        /// <summary>
        /// Checks the glyph locations of a font with TrueType outlines: every offset inside the glyph table, in order,
        /// and every glyph that is not empty long enough for the glyph header (its contour count and its box), which
        /// stb_truetype reads for any glyph it measures without checking the glyph's length.
        /// </summary>
        [[nodiscard]] core::result<void> check_glyph_locations(
          std::span<const std::byte> data,
          const table_range &head,
          const table_range &loca,
          const table_range &glyf,
          u16 glyphCount
        ) {
            const u16 format = read_u16(data, head.offset + 50);
            if (format > 1) {
                return unusable("its 'head' table names an unknown glyph location format");
            }
            const u64 entrySize = format == 0 ? 2 : 4;
            if (loca.length < (static_cast<u64>(glyphCount) + 1) * entrySize) {
                return unusable("its 'loca' table is shorter than its glyph count");
            }
            u64 previous = 0;
            for (u64 glyph = 0; glyph <= glyphCount; ++glyph) {
                const u64 address = loca.offset + glyph * entrySize;
                const u64 location = format == 0
                  ? static_cast<u64>(read_u16(data, address)) * 2
                  : static_cast<u64>(read_u32(data, address));
                if (location < previous || location > glyf.length) {
                    return unusable("its 'loca' table points outside the glyph table");
                }
                const u64 length = location - previous;
                if (glyph > 0 && length != 0 && length < GLYPH_HEADER_SIZE) {
                    return unusable(std::format(
                      "its glyph {} is {} bytes long, too short for a glyph header",
                      glyph - 1,
                      length
                    ));
                }
                previous = location;
            }
            return core::result<void>::success();
        }
    }

    core::result<void> check_font_data(std::span<const std::byte> data, std::span<const character_range> characters) {
        if (data.size() < TABLE_DIRECTORY_OFFSET) {
            return unusable("it is too short to be a font");
        }
        const u32 version = read_u32(data, 0);
        if (version == SFNT_COLLECTION) {
            return unusable("font collections (.ttc) are not supported; use the file of the single font");
        }
        if (version != SFNT_TRUE_TYPE && version != SFNT_APPLE_TRUE_TYPE && version != SFNT_OPEN_TYPE_CFF) {
            return unusable("it is not a TrueType or OpenType font");
        }
        const u16 tableCount = read_u16(data, 4);
        if (!in_range(data, TABLE_DIRECTORY_OFFSET, static_cast<u64>(tableCount) * TABLE_RECORD_SIZE)) {
            return unusable("its table directory is cut short");
        }
        for (u64 index = 0; index < tableCount; ++index) {
            const u64 record = TABLE_DIRECTORY_OFFSET + index * TABLE_RECORD_SIZE;
            if (!in_range(data, read_u32(data, record + 8), read_u32(data, record + 12))) {
                return unusable("one of its tables lies outside the file");
            }
        }

        const table_range cmap = find_table(data, tableCount, opentype_tag("cmap"));
        const table_range head = find_table(data, tableCount, opentype_tag("head"));
        const table_range hhea = find_table(data, tableCount, opentype_tag("hhea"));
        const table_range hmtx = find_table(data, tableCount, opentype_tag("hmtx"));
        const table_range maxp = find_table(data, tableCount, opentype_tag("maxp"));
        const table_range glyf = find_table(data, tableCount, opentype_tag("glyf"));
        const table_range loca = find_table(data, tableCount, opentype_tag("loca"));
        const table_range cff = find_table(data, tableCount, opentype_tag("CFF "));
        for (const auto &[range, name] : {
          std::pair<const table_range *, std::string_view>{&cmap, "cmap"},
          std::pair<const table_range *, std::string_view>{&head, "head"},
          std::pair<const table_range *, std::string_view>{&hhea, "hhea"},
          std::pair<const table_range *, std::string_view>{&hmtx, "hmtx"},
          std::pair<const table_range *, std::string_view>{&maxp, "maxp"},
        }) {
            if (!range->found) {
                return unusable(std::format("it has no '{}' table", name));
            }
        }
        // The rasteriser reads TrueType outlines when a 'glyf' table exists and CFF outlines otherwise; it walks CFF
        // data in a buffer it sizes at 512 MiB rather than the table, so nothing short of the whole CFF structure
        // could be vouched for. The editor reads TrueType outlines only.
        if (!glyf.found) {
            if (cff.found) {
                return unusable(
                  "it has CFF outlines (OpenType .otf), which the editor does not read; use the family's .ttf file"
                );
            }
            return unusable("it has no 'glyf' table (no TrueType outlines)");
        }
        if (!loca.found) {
            return unusable("it has no 'loca' table");
        }

        if (head.length < 54 || read_u32(data, head.offset + 12) != HEAD_MAGIC) {
            return unusable("its 'head' table is damaged");
        }
        const u16 unitsPerEm = read_u16(data, head.offset + 18);
        if (unitsPerEm < MIN_UNITS_PER_EM || unitsPerEm > MAX_UNITS_PER_EM) {
            return unusable(std::format(
              "its 'head' table gives {} units per em, outside the {} to {} OpenType allows",
              unitsPerEm,
              MIN_UNITS_PER_EM,
              MAX_UNITS_PER_EM
            ));
        }
        if (maxp.length < 6) {
            return unusable("its 'maxp' table is damaged");
        }
        const u16 glyphCount = read_u16(data, maxp.offset + 4);
        if (glyphCount == 0) {
            return unusable("it has no glyphs");
        }
        if (hhea.length < 36) {
            return unusable("its 'hhea' table is damaged");
        }
        if (read_i16(data, hhea.offset + 4) == read_i16(data, hhea.offset + 6)) {
            return unusable("its 'hhea' table gives no line height");
        }
        const u64 longMetrics = read_u16(data, hhea.offset + 34);
        const u64 shortMetrics = glyphCount > longMetrics ? glyphCount - longMetrics : 0;
        if (longMetrics == 0 || hmtx.length < longMetrics * 4 + shortMetrics * 2) {
            return unusable("its 'hmtx' table is shorter than its glyph count");
        }

        CONJURE_TRY(check_glyph_locations(data, head, loca, glyf, glyphCount));
        return check_character_map(data.subspan(cmap.offset, cmap.length), glyphCount, characters);
    }
}
