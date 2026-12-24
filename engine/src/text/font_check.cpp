#include "conjure/text/font_check.h"

#include "conjure/text/byte_reader.h"
#include "conjure/text/opentype_font.h"

#include <algorithm>
#include <format>
#include <memory>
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

        // The flags of a composite glyph's component that say how long its record is and whether another follows.
        constexpr u32 COMPONENT_ARGUMENTS_ARE_WORDS = 0x0001;
        constexpr u32 COMPONENT_HAS_SCALE = 0x0008;
        constexpr u32 COMPONENT_HAS_MORE = 0x0020;
        constexpr u32 COMPONENT_HAS_TWO_SCALES = 0x0040;
        constexpr u32 COMPONENT_HAS_MATRIX = 0x0080;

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
          std::span<const character_range> characters,
          character_map_rule rule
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
                    if (!format4_glyph(table, subtable, character, glyph, rule)) {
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
          std::span<const character_range> characters,
          character_map_rule rule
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
                return check_format4(table, subtable, glyphCount, characters, rule);
            }
            if (format == 12) {
                return check_format12(table, subtable, glyphCount, characters);
            }
            return unusable(
              std::format("its Unicode character map has format {}; Conjure reads formats 4 and 12", format)
            );
        }

        /// <summary>
        /// The 'loca' entry of that index: where the glyph starts in 'glyf', which is where the one before it ends.
        /// </summary>
        [[nodiscard]] u64 glyph_location(
          std::span<const std::byte> data,
          const table_range &loca,
          u16 format,
          u64 index
        ) noexcept {
            return format == 0
              ? static_cast<u64>(read_u16(data, loca.offset + index * 2)) * 2
              : static_cast<u64>(read_u32(data, loca.offset + index * 4));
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
                const u64 location = glyph_location(data, loca, format, glyph);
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

        /*-------------------------------------------------------------------*/
        // Composite glyphs (OpenType glyf)

        /// <summary>
        /// What a composite glyph expands to, once its walk is done.
        /// </summary>
        struct composite_glyph {
            u32 components = 0;     // glyphs loaded to draw it besides itself, each as often as it is loaded
            u8 depth = 0;           // composite glyphs above one another, itself included; 0 for any other glyph
            bool open = false;      // its components are being walked
        };

        /// <summary>
        /// Walks the composite glyphs of a font whose glyph locations are checked. Rasterisers load a component as
        /// often as it is named (FreeType limits only how deep they nest), so thirty glyphs of two components each,
        /// every one naming the next, take 2^30 loads. Each glyph is walked once, whatever names it.
        /// </summary>
        class composite_walk {
            private:
                std::span<const std::byte> mData = {};
                table_range mLoca = {};
                table_range mGlyf = {};
                u16 mFormat = 0;
                u16 mGlyphCount = 0;
                // One per glyph, null until the first composite glyph. Not a vector: MSVC's debug library allocates for
                // an empty one, and a font without composite glyphs is checked without allocating.
                std::unique_ptr<composite_glyph[]> mGlyphs = nullptr;

            public:
                composite_walk(
                  std::span<const std::byte> data,
                  const table_range &head,
                  const table_range &loca,
                  const table_range &glyf,
                  u16 glyphCount
                ) :
                    mData(data),
                    mLoca(loca),
                    mGlyf(glyf),
                    mFormat(read_u16(data, head.offset + 50)),
                    mGlyphCount(glyphCount) {}

            public:
                [[nodiscard]] core::result<void> check() {
                    for (u32 glyph = 0; glyph < mGlyphCount; ++glyph) {
                        if (is_composite(static_cast<u16>(glyph))) {
                            CONJURE_TRY(expand(static_cast<u16>(glyph), 1));
                        }
                    }
                    return core::result<void>::success();
                }

            private:
                [[nodiscard]] bool is_composite(u16 glyph) const noexcept {
                    const u64 begin = glyph_location(mData, mLoca, mFormat, glyph);
                    const u64 end = glyph_location(mData, mLoca, mFormat, static_cast<u64>(glyph) + 1);
                    return end > begin && read_i16(mData, mGlyf.offset + begin) < 0;
                }

                /// <summary>
                /// Fills in a composite glyph's entry. 'level' counts the composite glyphs from the one check() began
                /// with to this one, so the recursion is as shallow as the nesting may be.
                /// </summary>
                [[nodiscard]] core::result<void> expand(u16 glyph, u32 level) {
                    if (mGlyphs == nullptr) {
                        mGlyphs = std::make_unique<composite_glyph[]>(mGlyphCount);
                    }
                    if (mGlyphs[glyph].depth != 0) {
                        return core::result<void>::success();
                    }
                    if (mGlyphs[glyph].open) {
                        return unusable(std::format("its composite glyph {} contains itself", glyph));
                    }
                    if (level > MAX_COMPOSITE_DEPTH) {
                        return too_deep(glyph);
                    }
                    mGlyphs[glyph].open = true;

                    u64 position = mGlyf.offset + glyph_location(mData, mLoca, mFormat, glyph) + GLYPH_HEADER_SIZE;
                    const u64 end = mGlyf.offset +
                      glyph_location(mData, mLoca, mFormat, static_cast<u64>(glyph) + 1);
                    u32 components = 0;
                    u32 depth = 1;
                    bool more = true;
                    while (more) {
                        const u32 flags = read_u16(mData, position);
                        const u16 component = read_u16(mData, position + 2);
                        position += component_size(flags);
                        if (position > end) {
                            return unusable(
                              std::format("the components of its composite glyph {} are cut short", glyph)
                            );
                        }
                        more = (flags & COMPONENT_HAS_MORE) != 0;
                        ++components;
                        // An id past the last glyph draws nothing, or has the rasteriser refuse the glyph.
                        if (component < mGlyphCount && is_composite(component)) {
                            CONJURE_TRY(expand(component, level + 1));
                            components += mGlyphs[component].components;
                            depth = std::max(depth, mGlyphs[component].depth + 1u);
                        }
                        // Both terms are at most the limit and one, so the sum does not wrap.
                        if (components > MAX_COMPOSITE_COMPONENTS) {
                            return unusable(std::format(
                              "its composite glyph {} expands to more than {} components",
                              glyph,
                              MAX_COMPOSITE_COMPONENTS
                            ));
                        }
                        if (depth > MAX_COMPOSITE_DEPTH) {
                            return too_deep(glyph);
                        }
                    }
                    mGlyphs[glyph] = {.components = components, .depth = static_cast<u8>(depth), .open = false};
                    return core::result<void>::success();
                }

                [[nodiscard]] static core::error too_deep(u16 glyph) {
                    return unusable(std::format(
                      "its composite glyph {} is part of composite glyphs nested more than {} deep",
                      glyph,
                      MAX_COMPOSITE_DEPTH
                    ));
                }

                /// <summary>
                /// The bytes of a component's record: its flags, its glyph, two arguments and up to four scales.
                /// </summary>
                [[nodiscard]] static u64 component_size(u32 flags) noexcept {
                    const u64 size = (flags & COMPONENT_ARGUMENTS_ARE_WORDS) != 0 ? 8u : 6u;
                    if ((flags & COMPONENT_HAS_SCALE) != 0) {
                        return size + 2;
                    }
                    if ((flags & COMPONENT_HAS_TWO_SCALES) != 0) {
                        return size + 4;
                    }
                    return (flags & COMPONENT_HAS_MATRIX) != 0 ? size + 8 : size;
                }
        };

        /*-------------------------------------------------------------------*/
        // CFF outlines (Adobe Technical Note 5176)

        constexpr u64 CFF_HEADER_SIZE = 4;

        // The operands and the operators of a CFF dictionary the check tells apart. Operators end at 21; the bytes that
        // are neither they nor an operand are reserved.
        constexpr u32 CFF_OPERATOR_ESCAPE = 12;
        constexpr u32 CFF_OPERATOR_CHAR_STRINGS = 17;
        constexpr u32 CFF_OPERATOR_LAST = 21;
        constexpr u32 CFF_OPERAND_I16 = 28;
        constexpr u32 CFF_OPERAND_I32 = 29;
        constexpr u32 CFF_OPERAND_REAL = 30;
        constexpr u32 CFF_OPERAND_FIRST_ONE_BYTE = 32;
        constexpr u32 CFF_OPERAND_FIRST_POSITIVE = 247;
        constexpr u32 CFF_OPERAND_FIRST_NEGATIVE = 251;
        constexpr u32 CFF_OPERAND_RESERVED = 255;

        /// <summary>
        /// A CFF index: how many items it has, where the first one starts and where the index ends.
        /// </summary>
        struct cff_index {
            u64 count = 0;
            u64 data = 0;
            u64 firstEnd = 0;
            u64 end = 0;
        };

        /// <summary>
        /// Reads the index at 'start'; false when it does not lie inside the table or its items are out of order.
        /// </summary>
        [[nodiscard]] bool read_cff_index(std::span<const std::byte> table, u64 start, cff_index &outIndex) noexcept {
            outIndex = {};
            if (!in_range(table, start, 2)) {
                return false;
            }
            outIndex.count = read_u16(table, start);
            if (outIndex.count == 0) {
                outIndex.data = start + 2;
                outIndex.firstEnd = outIndex.data;
                outIndex.end = outIndex.data;
                return true;
            }
            const u64 offsetSize = read_u8(table, start + 2);
            const u64 offsets = start + 3;
            if (offsetSize < 1 || offsetSize > 4 || !in_range(table, offsets, (outIndex.count + 1) * offsetSize)) {
                return false;
            }
            const auto offset_at = [table, offsets, offsetSize](u64 item) noexcept {
                u64 offset = 0;
                for (u64 index = 0; index < offsetSize; ++index) {
                    offset = (offset << 8) | static_cast<u64>(read_u8(table, offsets + item * offsetSize + index));
                }
                return offset;
            };
            // Offsets count from the byte before the items, so the first one is 1.
            u64 previous = offset_at(0);
            if (previous != 1) {
                return false;
            }
            const u64 base = offsets + (outIndex.count + 1) * offsetSize - 1;
            for (u64 item = 1; item <= outIndex.count; ++item) {
                const u64 offset = offset_at(item);
                if (offset < previous) {
                    return false;
                }
                if (item == 1) {
                    outIndex.firstEnd = base + offset;
                }
                previous = offset;
            }
            outIndex.data = base + 1;
            outIndex.end = base + previous;
            return in_range(table, 0, outIndex.end);
        }

        /// <summary>
        /// Where a top dictionary says the index of outlines starts, from the start of the table; 0 when it does not,
        /// or not in one way only. Readers differ about an operator that has two numbers or appears twice (FreeType
        /// takes the first number of the last one), so such a dictionary is refused, and so is a reserved byte.
        /// </summary>
        [[nodiscard]] u64 find_cff_char_strings(std::span<const std::byte> table, u64 begin, u64 end) noexcept {
            u64 place = 0;
            i64 operand = 0;
            u32 operands = 0;       // since the last operator
            u64 position = begin;
            while (position < end) {
                const u32 lead = read_u8(table, position);
                const u32 next = read_u8(table, position + 1);
                ++position;
                if (lead <= CFF_OPERATOR_LAST) {
                    if (lead == CFF_OPERATOR_CHAR_STRINGS) {
                        if (place != 0 || operands != 1 || operand <= 0) {
                            return 0;
                        }
                        place = static_cast<u64>(operand);
                    }
                    operands = 0;
                    position += lead == CFF_OPERATOR_ESCAPE ? 1u : 0u;
                    continue;
                }
                ++operands;
                if (lead == CFF_OPERAND_I16) {
                    operand = read_i16(table, position);
                    position += 2;
                } else if (lead == CFF_OPERAND_I32) {
                    operand = static_cast<i32>(read_u32(table, position));
                    position += 4;
                } else if (lead == CFF_OPERAND_REAL) {
                    // Two digits a byte, up to the byte with a digit of 15. No offset is a real number.
                    operand = 0;
                    bool more = true;
                    while (more && position < end) {
                        const u32 digits = read_u8(table, position);
                        more = (digits >> 4u) != 0xFu && (digits & 0xFu) != 0xFu;
                        ++position;
                    }
                } else if (lead >= CFF_OPERAND_FIRST_ONE_BYTE && lead < CFF_OPERAND_FIRST_POSITIVE) {
                    operand = static_cast<i64>(lead) - 139;
                } else if (lead >= CFF_OPERAND_FIRST_POSITIVE && lead < CFF_OPERAND_FIRST_NEGATIVE) {
                    operand = (static_cast<i64>(lead) - 247) * 256 + static_cast<i64>(next) + 108;
                    ++position;
                } else if (lead >= CFF_OPERAND_FIRST_NEGATIVE && lead < CFF_OPERAND_RESERVED) {
                    operand = (251 - static_cast<i64>(lead)) * 256 - static_cast<i64>(next) - 108;
                    ++position;
                } else {
                    return 0;
                }
            }
            return place;
        }

        /// <summary>
        /// Checks a 'CFF ' table up to its outlines: the header, the indexes of names, top dictionaries, strings and
        /// subroutines, and an index of outlines with one for every glyph. FreeType reads each outline within the
        /// table, so they are not checked.
        /// </summary>
        [[nodiscard]] core::result<void> check_cff_table(std::span<const std::byte> table, u16 glyphCount) {
            if (table.size() < CFF_HEADER_SIZE) {
                return unusable("its 'CFF ' table is cut short");
            }
            const u32 major = read_u8(table, 0);
            if (major != 1) {
                return unusable(std::format("its 'CFF ' table has version {}; Conjure reads version 1", major));
            }
            const u64 headerSize = read_u8(table, 2);
            cff_index names = {};
            cff_index dictionaries = {};
            cff_index strings = {};
            cff_index subroutines = {};
            const bool readable = headerSize >= CFF_HEADER_SIZE && read_cff_index(table, headerSize, names) &&
              read_cff_index(table, names.end, dictionaries) && read_cff_index(table, dictionaries.end, strings) &&
              read_cff_index(table, strings.end, subroutines);
            if (!readable) {
                return unusable("its 'CFF ' table is cut short or damaged");
            }
            if (dictionaries.count != 1) {
                return unusable(std::format(
                  "its 'CFF ' table holds {} fonts, where an OpenType font holds one",
                  dictionaries.count
                ));
            }
            const u64 charStrings = find_cff_char_strings(table, dictionaries.data, dictionaries.firstEnd);
            cff_index outlines = {};
            if (charStrings == 0 || !read_cff_index(table, charStrings, outlines)) {
                return unusable("its 'CFF ' table is cut short or damaged: its outlines cannot be found");
            }
            if (outlines.count < glyphCount) {
                return unusable(std::format(
                  "its 'CFF ' table holds {} outlines, but it has {} glyphs",
                  outlines.count,
                  glyphCount
                ));
            }
            return core::result<void>::success();
        }
    }

    core::result<void> check_font_data(
      std::span<const std::byte> data,
      std::span<const character_range> characters,
      font_outlines outlines,
      character_map_rule rule
    ) {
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
        // FreeType takes the outlines an "OTTO" file has from its 'CFF ' table and any other file's from 'glyf',
        // whatever other tables there are (its two drivers each refuse the other's files).
        const bool readsCff = outlines == font_outlines::TRUE_TYPE_OR_CFF && version == SFNT_OPEN_TYPE_CFF;
        if (readsCff) {
            // FreeType looks for 'CFF2' first, so a 'CFF ' table beside it is not the one it would draw.
            if (find_table(data, tableCount, opentype_tag("CFF2")).found) {
                return unusable("it has CFF2 outlines, which Conjure does not read; use the family's .ttf file");
            }
            if (!cff.found) {
                return unusable("it has no 'CFF ' table, though it says its outlines are CFF");
            }
        }
        // stb_truetype reads TrueType outlines when a 'glyf' table exists and CFF outlines otherwise; it walks CFF
        // data in a buffer it sizes at 512 MiB rather than the table, so nothing short of the whole CFF structure
        // could be vouched for. For it, only TrueType outlines pass.
        if (!readsCff && !glyf.found) {
            if (cff.found && outlines == font_outlines::TRUE_TYPE) {
                return unusable(
                  "it has CFF outlines (OpenType .otf), which are not read here; use the family's .ttf file"
                );
            }
            return unusable("it has no 'glyf' table (no TrueType outlines)");
        }
        if (!readsCff && !loca.found) {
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

        if (readsCff) {
            CONJURE_TRY(check_cff_table(data.subspan(cff.offset, cff.length), glyphCount));
        } else {
            CONJURE_TRY(check_glyph_locations(data, head, loca, glyf, glyphCount));
            CONJURE_TRY(composite_walk(data, head, loca, glyf, glyphCount).check());
        }
        return check_character_map(data.subspan(cmap.offset, cmap.length), glyphCount, characters, rule);
    }
}
