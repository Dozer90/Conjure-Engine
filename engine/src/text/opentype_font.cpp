#include "conjure/text/opentype_font.h"

#include "conjure/text/byte_reader.h"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <format>
#include <string>
#include <utility>

namespace conjure::text {

    namespace {
        constexpr u32 OPENTYPE_FONT_SFNT_TRUE_TYPE = 0x00010000u;
        constexpr u32 OPENTYPE_FONT_SFNT_APPLE_TRUE_TYPE = opentype_tag("true");
        constexpr u32 OPENTYPE_FONT_SFNT_OPEN_TYPE_CFF = opentype_tag("OTTO");
        constexpr u32 OPENTYPE_FONT_SFNT_COLLECTION = opentype_tag("ttcf");
        constexpr u64 OPENTYPE_FONT_TABLE_DIRECTORY_OFFSET = 12;
        constexpr u64 OPENTYPE_FONT_TABLE_RECORD_SIZE = 16;
        constexpr u16 OPENTYPE_FONT_PLATFORM_UNICODE = 0;
        constexpr u16 OPENTYPE_FONT_PLATFORM_MICROSOFT = 3;
        constexpr u16 OPENTYPE_FONT_MICROSOFT_UNICODE_BMP = 1;
        constexpr u16 OPENTYPE_FONT_MICROSOFT_UNICODE_FULL = 10;
        constexpr u32 OPENTYPE_FONT_LAST_CODE_POINT = 0x10FFFF;

        // The sizes of the table parts read here (OpenType: head, hhea, maxp).
        constexpr u64 HEAD_MIN_LENGTH = 54;
        constexpr u64 HHEA_MIN_LENGTH = 36;
        constexpr u64 MAXP_MIN_LENGTH = 6;

        [[nodiscard]] core::error opentype_font_unusable(std::string reason) {
            return core::error(core::error_code::INVALID_ARGUMENT, std::move(reason));
        }

        /// <summary>
        /// The table record of a tag as stb_truetype finds it: the first one naming it.
        /// </summary>
        [[nodiscard]] const font_table *opentype_font_find_table(
          const std::vector<std::pair<u32, font_table>> &tables,
          u32 tag
        ) noexcept {
            for (const auto &[recordTag, table] : tables) {
                if (recordTag == tag) {
                    return &table;
                }
            }
            return nullptr;
        }

        /*-------------------------------------------------------------------*/
        // OpenType layout structures shared by the kerning readers (GPOS and its coverage and class definitions)

        constexpr u16 OPENTYPE_FONT_GPOS_PAIR_ADJUSTMENT = 2;
        constexpr u16 OPENTYPE_FONT_GPOS_EXTENSION = 9;
        constexpr u16 OPENTYPE_FONT_VALUE_X_ADVANCE = 0x0004;
        constexpr u16 OPENTYPE_FONT_KERN_HORIZONTAL = 0x0001;
        constexpr u16 OPENTYPE_FONT_KERN_MINIMUM = 0x0002;
        constexpr u16 OPENTYPE_FONT_KERN_CROSS_STREAM = 0x0004;
        constexpr u64 OPENTYPE_FONT_KERN_PAIR_SIZE = 6;
        constexpr u64 OPENTYPE_FONT_KERN_SUBTABLE_HEADER = 14;

        // The most lookup indices the 'kern' features list together: as many as a lookup list can hold.
        constexpr u64 OPENTYPE_FONT_MAX_FEATURE_LOOKUPS = 65535;

        [[nodiscard]] core::error opentype_font_damaged_kerning(std::string_view table, std::string_view what) {
            return opentype_font_unusable(std::format("its '{}' kerning is damaged: {}", table, what));
        }

        /// <summary>
        /// The bytes of one value record of a pair adjustment: two per field its format sets (the low eight bits; the
        /// device-table offsets among them are two bytes each too).
        /// </summary>
        [[nodiscard]] u64 opentype_font_value_record_size(u16 valueFormat) noexcept {
            return static_cast<u64>(std::popcount(static_cast<u32>(valueFormat & 0x00FFu))) * 2;
        }

        /// <summary>
        /// The XAdvance of the value record at 'record' (0 when its format has none).
        /// </summary>
        [[nodiscard]] i32 opentype_font_x_advance(
          std::span<const std::byte> data,
          u64 record,
          u16 valueFormat
        ) noexcept {
            if ((valueFormat & OPENTYPE_FONT_VALUE_X_ADVANCE) == 0) {
                return 0;
            }
            // XPlacement and YPlacement come first when present.
            const u64 before = static_cast<u64>(std::popcount(static_cast<u32>(valueFormat & 0x0003u))) * 2;
            return read_i16(data, record + before);
        }

        /// <summary>
        /// True when a coverage table (format 1 or 2) lies inside the data.
        /// </summary>
        [[nodiscard]] bool opentype_font_coverage_fits(std::span<const std::byte> data, u64 coverage) noexcept {
            const u16 format = read_u16(data, coverage);
            const u64 count = read_u16(data, coverage + 2);
            if (format == 1) {
                return in_range(data, coverage, 4 + count * 2);
            }
            return format == 2 && in_range(data, coverage, 4 + count * 6);
        }

        /// <summary>
        /// The coverage index of a glyph in a checked coverage table (a binary search: OpenType keeps coverage
        /// sorted), -1 when it is not covered.
        /// </summary>
        [[nodiscard]] i64 opentype_font_coverage_index(
          std::span<const std::byte> data,
          u64 coverage,
          u16 glyph
        ) noexcept {
            const u16 format = read_u16(data, coverage);
            u64 low = 0;
            u64 high = read_u16(data, coverage + 2);
            while (low < high) {
                const u64 middle = low + ((high - low) >> 1);
                if (format == 1) {
                    const u16 value = read_u16(data, coverage + 4 + middle * 2);
                    if (glyph < value) {
                        high = middle;
                    } else if (glyph > value) {
                        low = middle + 1;
                    } else {
                        return static_cast<i64>(middle);
                    }
                    continue;
                }
                const u64 range = coverage + 4 + middle * 6;
                const u16 first = read_u16(data, range);
                const u16 last = read_u16(data, range + 2);
                if (glyph < first) {
                    high = middle;
                } else if (glyph > last) {
                    low = middle + 1;
                } else {
                    return static_cast<i64>(read_u16(data, range + 4)) + (glyph - first);
                }
            }
            return -1;
        }

        /// <summary>
        /// True when a class definition (format 1 or 2) lies inside the data; offset 0 (none) counts as fitting.
        /// </summary>
        [[nodiscard]] bool opentype_font_class_definition_fits(
          std::span<const std::byte> data,
          u64 subtable,
          u16 offset
        ) noexcept {
            if (offset == 0) {
                return true;
            }
            const u64 definition = subtable + offset;
            const u16 format = read_u16(data, definition);
            if (format == 1) {
                return in_range(data, definition, 6 + static_cast<u64>(read_u16(data, definition + 4)) * 2);
            }
            return format == 2 && in_range(data, definition, 4 + static_cast<u64>(read_u16(data, definition + 2)) * 6);
        }

        /// <summary>
        /// The class a checked class definition gives a glyph; 0 for a glyph it does not list or no definition.
        /// </summary>
        [[nodiscard]] u16 opentype_font_glyph_class(
          std::span<const std::byte> data,
          u64 subtable,
          u16 offset,
          u16 glyph
        ) noexcept {
            if (offset == 0) {
                return 0;
            }
            const u64 definition = subtable + offset;
            if (read_u16(data, definition) == 1) {
                const u16 first = read_u16(data, definition + 2);
                const u16 count = read_u16(data, definition + 4);
                if (glyph < first || glyph - first >= count) {
                    return 0;
                }
                return read_u16(data, definition + 6 + static_cast<u64>(glyph - first) * 2);
            }
            u64 low = 0;
            u64 high = read_u16(data, definition + 2);
            while (low < high) {
                const u64 middle = low + ((high - low) >> 1);
                const u64 range = definition + 4 + middle * 6;
                if (glyph < read_u16(data, range)) {
                    high = middle;
                } else if (glyph > read_u16(data, range + 2)) {
                    low = middle + 1;
                } else {
                    return read_u16(data, range + 4);
                }
            }
            return 0;
        }

        /// <summary>
        /// Checks a pair adjustment subtable (at 'subtable' in the GPOS table) fits; true for a format the
        /// specification does not define, which the queries skip.
        /// </summary>
        [[nodiscard]] core::result<bool> opentype_font_check_pair_subtable(
          std::span<const std::byte> gpos,
          u64 subtable,
          u16 lookup
        ) {
            const u16 format = read_u16(gpos, subtable);
            if (format != 1 && format != 2) {
                return false;
            }
            const u16 valueFormat1 = read_u16(gpos, subtable + 4);
            const u16 valueFormat2 = read_u16(gpos, subtable + 6);
            const u64 recordValues = opentype_font_value_record_size(valueFormat1) +
              opentype_font_value_record_size(valueFormat2);
            const u16 coverage = read_u16(gpos, subtable + 2);
            if (coverage == 0 || !opentype_font_coverage_fits(gpos, subtable + coverage)) {
                return opentype_font_damaged_kerning(
                  "GPOS",
                  std::format("lookup {} has a coverage table outside the table or of an unknown format", lookup)
                );
            }
            if (format == 1) {
                const u64 setCount = read_u16(gpos, subtable + 8);
                if (!in_range(gpos, subtable, 10 + setCount * 2)) {
                    return opentype_font_damaged_kerning(
                      "GPOS",
                      std::format("lookup {}'s pair sets are cut short", lookup)
                    );
                }
                for (u64 set = 0; set < setCount; ++set) {
                    const u64 pairSet = subtable + read_u16(gpos, subtable + 10 + set * 2);
                    const u64 pairs = read_u16(gpos, pairSet);
                    if (!in_range(gpos, pairSet, 2 + pairs * (2 + recordValues))) {
                        return opentype_font_damaged_kerning(
                          "GPOS",
                          std::format("pair set {} of lookup {} lies outside the table", set, lookup)
                        );
                    }
                }
                return true;
            }
            const u64 class1Count = read_u16(gpos, subtable + 12);
            const u64 class2Count = read_u16(gpos, subtable + 14);
            if (!in_range(gpos, subtable, 16 + class1Count * class2Count * recordValues)) {
                return opentype_font_damaged_kerning(
                  "GPOS",
                  std::format("lookup {}'s class pair records lie outside the table", lookup)
                );
            }
            if (!opentype_font_class_definition_fits(gpos, subtable, read_u16(gpos, subtable + 8)) ||
                !opentype_font_class_definition_fits(gpos, subtable, read_u16(gpos, subtable + 10))) {
                return opentype_font_damaged_kerning(
                  "GPOS",
                  std::format("lookup {} has a class definition outside the table or of an unknown format", lookup)
                );
            }
            return true;
        }

        /*-------------------------------------------------------------------*/
        // Pair adjustment queries, on subtables the parse has checked: a pair's left glyph is resolved apart from its
        // right one, so a fill over many pairs resolves each glyph once per subtable.

        // A format 2 subtable's second class for a glyph past its class count; class counts stop at 65535.
        constexpr u16 OPENTYPE_FONT_NO_CLASS = 0xFFFF;

        /// <summary>
        /// What a pair adjustment subtable (at 'subtable' in 'data') reads for pairs that start with 'left': format 1,
        /// the offset of the glyph's pair set in 'data'; format 2, the glyph's first class. -1 when it applies to no
        /// such pair (the glyph is not covered, has no pair set, or its class is past the class count).
        /// </summary>
        [[nodiscard]] i64 opentype_font_pair_left(std::span<const std::byte> data, u64 subtable, u16 left) noexcept {
            const i64 coverageIndex = opentype_font_coverage_index(data, subtable + read_u16(data, subtable + 2), left);
            if (coverageIndex < 0) {
                return -1;
            }
            if (read_u16(data, subtable) == 1) {
                if (static_cast<u64>(coverageIndex) >= read_u16(data, subtable + 8)) {
                    return -1;
                }
                const u64 setOffset = read_u16(data, subtable + 10 + static_cast<u64>(coverageIndex) * 2);
                return static_cast<i64>(subtable + setOffset);
            }
            const u16 firstClass = opentype_font_glyph_class(data, subtable, read_u16(data, subtable + 8), left);
            if (firstClass >= read_u16(data, subtable + 12)) {
                return -1;
            }
            return firstClass;
        }

        /// <summary>
        /// The second class a format 2 subtable gives 'right'; OPENTYPE_FONT_NO_CLASS past its class count.
        /// </summary>
        [[nodiscard]] u16 opentype_font_pair_right_class(
          std::span<const std::byte> data,
          u64 subtable,
          u16 right
        ) noexcept {
            const u16 secondClass = opentype_font_glyph_class(data, subtable, read_u16(data, subtable + 10), right);
            if (secondClass >= read_u16(data, subtable + 14)) {
                return OPENTYPE_FONT_NO_CLASS;
            }
            return secondClass;
        }

        /// <summary>
        /// Format 1: the XAdvance of the record for 'right' in the pair set at 'pairSet' (a binary search: OpenType
        /// keeps a pair set sorted by its second glyph); false when the set has no record for it.
        /// </summary>
        [[nodiscard]] bool opentype_font_pair_set_value(
          std::span<const std::byte> data,
          u64 subtable,
          u64 pairSet,
          u16 right,
          i32 &outValue
        ) noexcept {
            const u16 valueFormat1 = read_u16(data, subtable + 4);
            const u64 recordSize = 2 + opentype_font_value_record_size(valueFormat1) +
              opentype_font_value_record_size(read_u16(data, subtable + 6));
            u64 low = 0;
            u64 high = read_u16(data, pairSet);
            while (low < high) {
                const u64 middle = low + ((high - low) >> 1);
                const u64 record = pairSet + 2 + middle * recordSize;
                const u16 second = read_u16(data, record);
                if (right < second) {
                    high = middle;
                } else if (right > second) {
                    low = middle + 1;
                } else {
                    outValue = opentype_font_x_advance(data, record + 2, valueFormat1);
                    return true;
                }
            }
            return false;
        }

        /// <summary>
        /// Format 2: the XAdvance of the record for a first and a second class, both inside their counts.
        /// </summary>
        [[nodiscard]] i32 opentype_font_class_pair_value(
          std::span<const std::byte> data,
          u64 subtable,
          u64 firstClass,
          u64 secondClass
        ) noexcept {
            const u16 valueFormat1 = read_u16(data, subtable + 4);
            const u64 recordValues = opentype_font_value_record_size(valueFormat1) +
              opentype_font_value_record_size(read_u16(data, subtable + 6));
            const u64 secondClassCount = read_u16(data, subtable + 14);
            const u64 record = subtable + 16 + (firstClass * secondClassCount + secondClass) * recordValues;
            return opentype_font_x_advance(data, record, valueFormat1);
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Character maps

    namespace {
        /// <summary>
        /// The segment stb_truetype's search lands on; false when the search would leave the table.
        /// </summary>
        [[nodiscard]] bool opentype_font_stb_segment(
          std::span<const std::byte> table,
          u64 subtable,
          char32_t character,
          u64 &outSegment
        ) noexcept {
            u64 searchRange = read_u16(table, subtable + 8) >> 1;
            u64 entrySelector = read_u16(table, subtable + 10);
            const u64 rangeShift = read_u16(table, subtable + 12) >> 1;
            const u64 endCodes = subtable + 14;

            // The search: an optional jump by rangeShift, then entrySelector halving steps from one entry before.
            u64 search = endCodes;
            if (!in_range(table, search + rangeShift * 2, 2)) {
                return false;
            }
            if (character >= read_u16(table, search + rangeShift * 2)) {
                search += rangeShift * 2;
            }
            search -= 2;
            while (entrySelector != 0) {
                searchRange >>= 1;
                if (!in_range(table, search + searchRange * 2, 2)) {
                    return false;
                }
                if (character > read_u16(table, search + searchRange * 2)) {
                    search += searchRange * 2;
                }
                --entrySelector;
                // Once the range is 0 every further step reads the same entry and moves nowhere.
                if (searchRange == 0) {
                    break;
                }
            }
            search += 2;
            // The rasteriser keeps the segment's index in 16 bits.
            outSegment = static_cast<u16>((search - endCodes) >> 1);
            return true;
        }

        /// <summary>
        /// The first of the segments that ends at or after the character; 'segmentCount' when none does. The segments
        /// are ordered by their ends; of a map where they are not, some segment comes out, or none.
        /// </summary>
        [[nodiscard]] u64 opentype_font_segment(
          std::span<const std::byte> table,
          u64 endCodes,
          u64 segmentCount,
          char32_t character
        ) noexcept {
            u64 low = 0;
            u64 high = segmentCount;
            while (low < high) {
                const u64 middle = low + ((high - low) >> 1);
                if (read_u16(table, endCodes + middle * 2) < character) {
                    low = middle + 1;
                } else {
                    high = middle;
                }
            }
            return low;
        }
    }

    bool format4_glyph(
      std::span<const std::byte> table,
      u64 subtable,
      char32_t character,
      u16 &outGlyph,
      character_map_rule rule
    ) noexcept {
        outGlyph = 0;
        if (character > 0xFFFFu) {
            return true;
        }
        const u64 segmentCount = read_u16(table, subtable + 6) >> 1;
        const u64 endCodes = subtable + 14;
        u64 item = 0;
        if (rule == character_map_rule::OPENTYPE) {
            item = opentype_font_segment(table, endCodes, segmentCount, character);
            if (item == segmentCount) {
                return true;
            }
        } else if (!opentype_font_stb_segment(table, subtable, character, item)) {
            return false;
        }
        const u64 startCodes = endCodes + segmentCount * 2 + 2;
        const u64 deltas = startCodes + segmentCount * 2;
        if (!in_range(table, startCodes + item * 2, 2) || !in_range(table, endCodes + item * 2, 2)) {
            return false;
        }
        const u16 start = read_u16(table, startCodes + item * 2);
        const u16 last = read_u16(table, endCodes + item * 2);
        if (character < start || character > last) {
            return true;
        }
        const u64 rangeOffsetAddress = deltas + segmentCount * 2 + item * 2;
        if (!in_range(table, rangeOffsetAddress, 2)) {
            return false;
        }
        if (!in_range(table, deltas + item * 2, 2)) {
            return false;
        }
        const u16 delta = read_u16(table, deltas + item * 2);
        const u16 rangeOffset = read_u16(table, rangeOffsetAddress);
        if (rangeOffset == 0) {
            outGlyph = static_cast<u16>(character + delta);         // modulo 65536
            return true;
        }
        const u64 glyphAddress = rangeOffsetAddress + rangeOffset + (character - start) * 2;
        if (!in_range(table, glyphAddress, 2)) {
            return false;
        }
        outGlyph = read_u16(table, glyphAddress);
        // stb_truetype returns the glyphIdArray entry as it is; OpenType adds idDelta to one that is a glyph.
        if (rule == character_map_rule::OPENTYPE && outGlyph != 0) {
            outGlyph = static_cast<u16>(outGlyph + delta);
        }
        return true;
    }

    u32 format12_glyph(std::span<const std::byte> table, u64 subtable, u64 groupCount, char32_t character) noexcept {
        u64 low = 0;
        u64 high = groupCount;
        while (low < high) {
            const u64 middle = low + ((high - low) >> 1);
            const u64 group = subtable + 16 + middle * 12;
            const u32 first = read_u32(table, group);
            const u32 last = read_u32(table, group + 4);
            if (character < first) {
                high = middle;
            } else if (character > last) {
                low = middle + 1;
            } else {
                return read_u32(table, group + 8) + (static_cast<u32>(character) - first);
            }
        }
        return 0;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Face metrics

    f32 face_metrics::line_ratio() const noexcept {
        const i32 height = static_cast<i32>(ascender) - static_cast<i32>(descender);
        if (unitsPerEm == 0 || height <= 0) {
            return 0.0f;
        }
        return static_cast<f32>(height) / static_cast<f32>(unitsPerEm);
    }

    core::result<face_metrics> read_face_metrics(std::span<const std::byte> data) {
        if (data.size() < OPENTYPE_FONT_TABLE_DIRECTORY_OFFSET) {
            return opentype_font_unusable("it is too short to be a font");
        }
        const u16 tableCount = read_u16(data, 4);
        if (!in_range(
              data,
              OPENTYPE_FONT_TABLE_DIRECTORY_OFFSET,
              static_cast<u64>(tableCount) * OPENTYPE_FONT_TABLE_RECORD_SIZE
            )) {
            return opentype_font_unusable("its table directory is cut short");
        }
        font_table head = {};
        font_table hhea = {};
        bool foundHead = false;
        bool foundHhea = false;
        for (u64 index = 0; index < tableCount; ++index) {
            const u64 record = OPENTYPE_FONT_TABLE_DIRECTORY_OFFSET + index * OPENTYPE_FONT_TABLE_RECORD_SIZE;
            const u32 tag = read_u32(data, record);
            const font_table table{read_u32(data, record + 8), read_u32(data, record + 12)};
            if (tag == opentype_tag("head") && !foundHead) {
                head = table;
                foundHead = true;
            } else if (tag == opentype_tag("hhea") && !foundHhea) {
                hhea = table;
                foundHhea = true;
            }
        }
        if (!foundHead || head.length < HEAD_MIN_LENGTH || !in_range(data, head.offset, head.length)) {
            return opentype_font_unusable("its 'head' table is missing or damaged");
        }
        if (!foundHhea || hhea.length < HHEA_MIN_LENGTH || !in_range(data, hhea.offset, hhea.length)) {
            return opentype_font_unusable("its 'hhea' table is missing or damaged");
        }
        face_metrics metrics = {};
        metrics.unitsPerEm = read_u16(data, head.offset + 18);
        metrics.ascender = read_i16(data, hhea.offset + 4);
        metrics.descender = read_i16(data, hhea.offset + 6);
        if (metrics.unitsPerEm < MIN_UNITS_PER_EM || metrics.unitsPerEm > MAX_UNITS_PER_EM) {
            return opentype_font_unusable(std::format(
              "its 'head' table gives {} units per em, outside the {} to {} OpenType allows",
              metrics.unitsPerEm,
              MIN_UNITS_PER_EM,
              MAX_UNITS_PER_EM
            ));
        }
        if (metrics.line_ratio() <= 0.0f) {
            return opentype_font_unusable("its 'hhea' table gives no line height");
        }
        return metrics;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Constructors and destructors

    opentype_font::opentype_font() = default;

    opentype_font::~opentype_font() = default;

    /*===========================================================================*/
    /*===========================================================================*/
    // Parsing

    core::result<opentype_font> opentype_font::parse(
      std::vector<std::byte> data,
      character_map_rule rule,
      kerning_tables kerning
    ) {
        opentype_font font = {};
        font.mData = std::move(data);
        font.mCharacterMapRule = rule;
        const std::span<const std::byte> bytes = font.mData;
        if (bytes.size() < OPENTYPE_FONT_TABLE_DIRECTORY_OFFSET) {
            return opentype_font_unusable("it is too short to be a font");
        }
        const u32 version = read_u32(bytes, 0);
        if (version == OPENTYPE_FONT_SFNT_COLLECTION) {
            return opentype_font_unusable("font collections (.ttc) are not supported");
        }
        if (
          version != OPENTYPE_FONT_SFNT_TRUE_TYPE && version != OPENTYPE_FONT_SFNT_APPLE_TRUE_TYPE &&
          version != OPENTYPE_FONT_SFNT_OPEN_TYPE_CFF
        ) {
            return opentype_font_unusable("it is not a TrueType or OpenType font");
        }
        const u16 tableCount = read_u16(bytes, 4);
        if (!in_range(
              bytes,
              OPENTYPE_FONT_TABLE_DIRECTORY_OFFSET,
              static_cast<u64>(tableCount) * OPENTYPE_FONT_TABLE_RECORD_SIZE
            )) {
            return opentype_font_unusable("its table directory is cut short");
        }
        font.mTables.reserve(tableCount);
        for (u64 index = 0; index < tableCount; ++index) {
            const u64 record = OPENTYPE_FONT_TABLE_DIRECTORY_OFFSET + index * OPENTYPE_FONT_TABLE_RECORD_SIZE;
            const u32 tag = read_u32(bytes, record);
            const font_table table{read_u32(bytes, record + 8), read_u32(bytes, record + 12)};
            if (!in_range(bytes, table.offset, table.length)) {
                return opentype_font_unusable("one of its tables lies outside the file");
            }
            font.mTables.emplace_back(tag, table);
        }

        core::result<face_metrics> metrics = read_face_metrics(bytes);
        if (!metrics.has_value()) {
            return std::move(metrics).get_error();
        }
        font.mMetrics = metrics.value();

        const font_table *maxp = opentype_font_find_table(font.mTables, opentype_tag("maxp"));
        if (maxp == nullptr || maxp->length < MAXP_MIN_LENGTH) {
            return opentype_font_unusable("its 'maxp' table is missing or damaged");
        }
        font.mGlyphCount = read_u16(bytes, maxp->offset + 4);
        if (font.mGlyphCount == 0) {
            return opentype_font_unusable("it has no glyphs");
        }
        // read_face_metrics found hhea (the same first record) and checked its length.
        const font_table *hhea = opentype_font_find_table(font.mTables, opentype_tag("hhea"));
        const font_table *hmtx = opentype_font_find_table(font.mTables, opentype_tag("hmtx"));
        font.mLongMetrics = hhea != nullptr ? read_u16(bytes, static_cast<u64>(hhea->offset) + 34) : 0;
        const u64 shortMetrics = font.mGlyphCount > font.mLongMetrics ? font.mGlyphCount - font.mLongMetrics : 0;
        if (hmtx == nullptr || font.mLongMetrics == 0 ||
            hmtx->length < static_cast<u64>(font.mLongMetrics) * 4 + shortMetrics * 2) {
            return opentype_font_unusable("its 'hmtx' table is missing or shorter than its glyph count");
        }
        font.mHorizontalMetrics = hmtx->offset;

        const font_table *cmap = opentype_font_find_table(font.mTables, opentype_tag("cmap"));
        if (cmap == nullptr || cmap->length < 4) {
            return opentype_font_unusable("its 'cmap' table is missing or damaged");
        }
        const std::span<const std::byte> map = bytes.subspan(cmap->offset, cmap->length);
        const u64 recordCount = read_u16(map, 2);
        if (!in_range(map, 4, recordCount * 8)) {
            return opentype_font_unusable("its character map is cut short");
        }
        u64 subtable = 0;
        bool selected = false;
        for (u64 index = 0; index < recordCount; ++index) {
            const u64 record = 4 + index * 8;
            const u16 platform = read_u16(map, record);
            const u16 encoding = read_u16(map, record + 2);
            const bool microsoftUnicode = platform == OPENTYPE_FONT_PLATFORM_MICROSOFT &&
              (encoding == OPENTYPE_FONT_MICROSOFT_UNICODE_BMP || encoding == OPENTYPE_FONT_MICROSOFT_UNICODE_FULL);
            if (microsoftUnicode || platform == OPENTYPE_FONT_PLATFORM_UNICODE) {
                subtable = read_u32(map, record + 4);
                selected = true;
            }
        }
        if (!selected) {
            return opentype_font_unusable("it has no Unicode character map");
        }
        const u16 format = read_u16(map, subtable);
        if (format == 4) {
            const u64 segmentCount = read_u16(map, subtable + 6) / 2;
            if (segmentCount == 0 || !in_range(map, subtable, 16 + segmentCount * 8)) {
                return opentype_font_unusable("its character map is cut short");
            }
        } else if (format == 12) {
            const u64 groupCount = read_u32(map, subtable + 12);
            if (!in_range(map, subtable, 16 + groupCount * 12)) {
                return opentype_font_unusable("its character map is cut short");
            }
        } else {
            return opentype_font_unusable(
              std::format("its Unicode character map has format {}; the kit reads formats 4 and 12", format)
            );
        }
        font.mCharacterMapTable = *cmap;
        font.mCharacterMap = static_cast<u32>(subtable);
        font.mCharacterMapFormat = format;

        if (kerning == kerning_tables::READ) {
            CONJURE_TRY(font.parse_gpos_kerning());
            if (!font.mGposKerning) {
                CONJURE_TRY(font.parse_kern_table());
            }
        }
        return font;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Public methods

    std::span<const std::byte> opentype_font::table(u32 tag) const noexcept {
        const font_table *found = opentype_font_find_table(mTables, tag);
        if (found == nullptr) {
            return {};
        }
        return std::span<const std::byte>(mData).subspan(found->offset, found->length);
    }

    u16 opentype_font::glyph_for(char32_t character) const noexcept {
        if (mCharacterMapFormat != 4 && mCharacterMapFormat != 12) {
            return 0;
        }
        const std::span<const std::byte> map =
          std::span<const std::byte>(mData).subspan(mCharacterMapTable.offset, mCharacterMapTable.length);
        u32 glyph = 0;
        if (mCharacterMapFormat == 12) {
            glyph = format12_glyph(map, mCharacterMap, read_u32(map, static_cast<u64>(mCharacterMap) + 12), character);
        } else {
            u16 found = 0;
            glyph = format4_glyph(map, mCharacterMap, character, found, mCharacterMapRule) ? found : 0u;
        }
        return glyph < mGlyphCount ? static_cast<u16>(glyph) : 0;
    }

    std::vector<std::pair<char32_t, u16>> opentype_font::characters() const {
        const std::span<const std::byte> map =
          std::span<const std::byte>(mData).subspan(mCharacterMapTable.offset, mCharacterMapTable.length);
        const u64 subtable = mCharacterMap;

        // The first and last characters of every segment (format 4) or group (format 12).
        std::vector<std::pair<u32, u32>> spans = {};
        if (mCharacterMapFormat == 4) {
            const u64 segmentCount = read_u16(map, subtable + 6) / 2;
            const u64 endCodes = subtable + 14;
            const u64 startCodes = endCodes + segmentCount * 2 + 2;
            spans.reserve(segmentCount);
            for (u64 segment = 0; segment < segmentCount; ++segment) {
                spans.emplace_back(read_u16(map, startCodes + segment * 2), read_u16(map, endCodes + segment * 2));
            }
        } else if (mCharacterMapFormat == 12) {
            const u64 groupCount = read_u32(map, subtable + 12);
            spans.reserve(groupCount);
            for (u64 group = 0; group < groupCount; ++group) {
                const u64 record = subtable + 16 + group * 12;
                spans.emplace_back(read_u32(map, record), read_u32(map, record + 4));
            }
        }
        std::sort(spans.begin(), spans.end());

        // Spans of a damaged map may overlap; 'next' is the first character no span has covered yet, so the work ends
        // at Unicode's last code point whatever the spans say.
        std::vector<std::pair<char32_t, u16>> mapped = {};
        u32 next = 0;
        for (const auto &[first, last] : spans) {
            const u32 end = std::min(last, OPENTYPE_FONT_LAST_CODE_POINT);
            for (u32 character = std::max(first, next); character <= end; ++character) {
                const u16 glyph = glyph_for(static_cast<char32_t>(character));
                if (glyph != 0) {
                    mapped.emplace_back(static_cast<char32_t>(character), glyph);
                }
            }
            next = std::max(next, end + 1);
        }
        return mapped;
    }

    u16 opentype_font::advance(u16 glyph) const noexcept {
        if (glyph >= mGlyphCount || mLongMetrics == 0) {
            return 0;
        }
        // Glyphs past the long metrics share the last long advance (OpenType hmtx).
        const u64 metric = glyph < mLongMetrics ? glyph : mLongMetrics - 1u;
        return read_u16(mData, static_cast<u64>(mHorizontalMetrics) + metric * 4);
    }

    bool opentype_font::has_kerning() const noexcept {
        return mGposKerning || mKernPairCount != 0;
    }

    i16 opentype_font::kerning(u16 left, u16 right) const noexcept {
        if (mGposKerning) {
            // Each lookup applies once (its first subtable that applies); the lookups' adjustments add up.
            i32 total = 0;
            bool lookupApplied = false;
            for (usize index = 0; index < mKerningSubtables.size(); ++index) {
                const auto [offset, lookup] = mKerningSubtables[index];
                if (index != 0 && mKerningSubtables[index - 1].second != lookup) {
                    lookupApplied = false;
                }
                if (lookupApplied) {
                    continue;
                }
                i32 value = 0;
                if (pair_adjustment(offset, left, right, value)) {
                    total += value;
                    lookupApplied = true;
                }
            }
            return static_cast<i16>(std::clamp(total, -32768, 32767));
        }

        // The legacy table: format 0 pairs sorted by (left, right), searched as one 32-bit key.
        const u32 key = (static_cast<u32>(left) << 16) | static_cast<u32>(right);
        u64 low = 0;
        u64 high = mKernPairCount;
        while (low < high) {
            const u64 middle = low + ((high - low) >> 1);
            const u64 pair = static_cast<u64>(mKernPairs) + middle * OPENTYPE_FONT_KERN_PAIR_SIZE;
            const u32 found = read_u32(mData, pair);
            if (key < found) {
                high = middle;
            } else if (key > found) {
                low = middle + 1;
            } else {
                return read_i16(mData, pair + 4);
            }
        }
        return 0;
    }

    core::result<std::vector<glyph_kerning>> opentype_font::kerning_pairs(std::span<const u16> glyphs) const {
        std::vector<glyph_kerning> pairs = {};
        if (!has_kerning() || glyphs.empty()) {
            return pairs;
        }
        // Divided rather than multiplied, so no count can overflow the comparison.
        const u64 subtables = std::max<u64>(mKerningSubtables.size(), 1);
        const u64 mostPairs = MAX_KERNING_READS / subtables;
        if (glyphs.size() > mostPairs / glyphs.size()) {
            return core::make_error(
              core::error_code::OUT_OF_RANGE,
              "its kerning has {} subtables, too many to read for every pair of {} glyphs",
              subtables,
              glyphs.size()
            );
        }
        if (!mGposKerning) {
            for (const u16 left : glyphs) {
                for (const u16 right : glyphs) {
                    const i16 value = kerning(left, right);
                    if (value != 0) {
                        pairs.push_back({left, right, value});
                    }
                }
            }
            return pairs;
        }

        // Every glyph's second class in each format 2 subtable, read once: a row of the glyphs per subtable offset, so
        // the entries of lookups that share a subtable share its row.
        const std::span<const std::byte> data = mData;
        const usize glyphCount = glyphs.size();
        std::vector<std::pair<u32, usize>> classSubtables = {};
        for (usize index = 0; index < mKerningSubtables.size(); ++index) {
            const u32 subtable = mKerningSubtables[index].first;
            if (read_u16(data, subtable) != 1) {
                classSubtables.emplace_back(subtable, index);
            }
        }
        std::sort(classSubtables.begin(), classSubtables.end());
        std::vector<usize> classRows(mKerningSubtables.size(), 0);
        std::vector<u16> secondClasses = {};
        usize row = 0;
        for (usize entry = 0; entry < classSubtables.size(); ++entry) {
            const auto [subtable, index] = classSubtables[entry];
            if (entry == 0 || classSubtables[entry - 1].first != subtable) {
                row = secondClasses.size();
                for (const u16 right : glyphs) {
                    secondClasses.push_back(opentype_font_pair_right_class(data, subtable, right));
                }
            }
            classRows[index] = row;
        }

        // One left glyph at a time, every right glyph at once, under kerning()'s rules: each lookup applies once to a
        // pair (its first subtable that applies), and the lookups' adjustments add up.
        std::vector<i32> totals(glyphCount, 0);
        std::vector<u8> lookupApplied(glyphCount, 0);
        for (const u16 left : glyphs) {
            std::fill(totals.begin(), totals.end(), 0);
            for (usize index = 0; index < mKerningSubtables.size(); ++index) {
                const auto [subtable, lookup] = mKerningSubtables[index];
                if (index == 0 || mKerningSubtables[index - 1].second != lookup) {
                    std::fill(lookupApplied.begin(), lookupApplied.end(), u8{0});
                }
                const i64 leftKey = opentype_font_pair_left(data, subtable, left);
                if (leftKey < 0) {
                    continue;
                }
                const u64 leftEntry = static_cast<u64>(leftKey);
                const bool pairSets = read_u16(data, subtable) == 1;
                for (usize rightIndex = 0; rightIndex < glyphCount; ++rightIndex) {
                    if (lookupApplied[rightIndex] != 0) {
                        continue;
                    }
                    i32 value = 0;
                    if (pairSets) {
                        if (!opentype_font_pair_set_value(data, subtable, leftEntry, glyphs[rightIndex], value)) {
                            continue;
                        }
                    } else {
                        const u16 secondClass = secondClasses[classRows[index] + rightIndex];
                        if (secondClass == OPENTYPE_FONT_NO_CLASS) {
                            continue;
                        }
                        value = opentype_font_class_pair_value(data, subtable, leftEntry, secondClass);
                    }
                    totals[rightIndex] += value;
                    lookupApplied[rightIndex] = 1;
                }
            }
            for (usize rightIndex = 0; rightIndex < glyphCount; ++rightIndex) {
                const i16 value = static_cast<i16>(std::clamp(totals[rightIndex], -32768, 32767));
                if (value != 0) {
                    pairs.push_back({left, glyphs[rightIndex], value});
                }
            }
        }
        return pairs;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Private methods

    core::result<void> opentype_font::parse_gpos_kerning() {
        const font_table *found = opentype_font_find_table(mTables, opentype_tag("GPOS"));
        if (found == nullptr) {
            return {};
        }
        const std::span<const std::byte> gpos = std::span<const std::byte>(mData).subspan(found->offset, found->length);
        if (read_u16(gpos, 0) != 1) {
            // A major version the reader does not know: no kerning from it, as a layout engine would ignore it.
            return {};
        }
        if (!in_range(gpos, 0, 10)) {
            return opentype_font_damaged_kerning("GPOS", "its header is cut short");
        }
        const u64 scriptList = read_u16(gpos, 4);
        const u64 featureList = read_u16(gpos, 6);
        const u64 lookupList = read_u16(gpos, 8);
        const u64 scriptCount = read_u16(gpos, scriptList);
        const u64 featureCount = read_u16(gpos, featureList);
        const u64 lookupCount = read_u16(gpos, lookupList);
        if (!in_range(gpos, scriptList, 2 + scriptCount * 6) || !in_range(gpos, featureList, 2 + featureCount * 6) ||
            !in_range(gpos, lookupList, 2 + lookupCount * 2)) {
            return opentype_font_damaged_kerning("GPOS", "its script, feature or lookup list is cut short");
        }

        // Which features have been read and which lookups they list: a file may repeat either index 65,535 times, so
        // each feature is read once and each lookup noted once. Features may share one list of lookups, so what they
        // list together is bounded too.
        std::vector<bool> featureRead(featureCount, false);
        std::vector<bool> lookupListed(lookupCount, false);
        u64 listed = 0;

        // The script: latn (the text this build sets is Latin), else DFLT, as a shaping engine picks the text's own
        // script first; the first of them whose default language system lists 'kern' lookups.
        for (const std::string_view wanted : {std::string_view("latn"), std::string_view("DFLT")}) {
            u64 script = 0;
            for (u64 record = 0; record < scriptCount && script == 0; ++record) {
                if (read_u32(gpos, scriptList + 2 + record * 6) == opentype_tag(wanted)) {
                    script = scriptList + read_u16(gpos, scriptList + 2 + record * 6 + 4);
                }
            }
            if (script == 0 || read_u16(gpos, script) == 0) {
                continue;
            }
            const u64 language = script + read_u16(gpos, script);
            const u64 featureIndices = read_u16(gpos, language + 4);
            if (!in_range(gpos, language, 6 + featureIndices * 2)) {
                return opentype_font_damaged_kerning("GPOS", "its default language system is cut short");
            }

            // The 'kern' features' lookups (the required feature's included).
            const u16 required = read_u16(gpos, language + 2);
            for (u64 index = 0; index <= featureIndices; ++index) {
                const u16 feature = index < featureIndices ? read_u16(gpos, language + 6 + index * 2) : required;
                if (feature >= featureCount || featureRead[feature]) {
                    continue;
                }
                featureRead[feature] = true;
                const u64 record = featureList + 2 + static_cast<u64>(feature) * 6;
                if (read_u32(gpos, record) != opentype_tag("kern")) {
                    continue;
                }
                const u64 featureTable = featureList + read_u16(gpos, record + 4);
                const u64 indexCount = read_u16(gpos, featureTable + 2);
                if (!in_range(gpos, featureTable, 4 + indexCount * 2)) {
                    return opentype_font_damaged_kerning("GPOS", "its 'kern' feature is cut short");
                }
                listed += indexCount;
                if (listed > OPENTYPE_FONT_MAX_FEATURE_LOOKUPS) {
                    return opentype_font_damaged_kerning(
                      "GPOS",
                      std::format("its 'kern' features list more than {} lookups", OPENTYPE_FONT_MAX_FEATURE_LOOKUPS)
                    );
                }
                for (u64 entry = 0; entry < indexCount; ++entry) {
                    const u16 lookup = read_u16(gpos, featureTable + 4 + entry * 2);
                    if (lookup < lookupCount) {
                        lookupListed[lookup] = true;
                        mGposKerning = true;
                    }
                }
            }
            if (mGposKerning) {
                break;
            }
        }

        // Those lookups in lookup-list order.
        u64 subtablesListed = 0;
        for (u64 index = 0; index < lookupCount; ++index) {
            if (!lookupListed[index]) {
                continue;
            }
            const u16 lookup = static_cast<u16>(index);
            const u64 lookupTable = lookupList + read_u16(gpos, lookupList + 2 + index * 2);
            const u16 type = read_u16(gpos, lookupTable);
            const u64 subtableCount = read_u16(gpos, lookupTable + 4);
            if (!in_range(gpos, lookupTable, 6 + subtableCount * 2)) {
                return opentype_font_damaged_kerning("GPOS", std::format("lookup {} is cut short", lookup));
            }
            if (type != OPENTYPE_FONT_GPOS_PAIR_ADJUSTMENT && type != OPENTYPE_FONT_GPOS_EXTENSION) {
                continue;
            }
            subtablesListed += subtableCount;
            if (subtablesListed > MAX_KERNING_SUBTABLES) {
                return opentype_font_damaged_kerning(
                  "GPOS",
                  std::format("its 'kern' feature reaches more than {} subtables", MAX_KERNING_SUBTABLES)
                );
            }
            const usize lookupStart = mKerningSubtables.size();
            for (u64 entry = 0; entry < subtableCount; ++entry) {
                u64 subtable = lookupTable + read_u16(gpos, lookupTable + 6 + entry * 2);
                if (type == OPENTYPE_FONT_GPOS_EXTENSION) {
                    // Extension format 1: the wrapped lookup type and a 32-bit offset from the extension subtable.
                    if (!in_range(gpos, subtable, 8) || read_u16(gpos, subtable) != 1) {
                        return opentype_font_damaged_kerning(
                          "GPOS",
                          std::format("lookup {} has an extension subtable that is cut short or unknown", lookup)
                        );
                    }
                    if (read_u16(gpos, subtable + 2) != OPENTYPE_FONT_GPOS_PAIR_ADJUSTMENT) {
                        continue;
                    }
                    subtable += read_u32(gpos, subtable + 4);
                }
                if (!in_range(gpos, subtable, 2)) {
                    return opentype_font_damaged_kerning(
                      "GPOS",
                      std::format("lookup {} has a subtable outside the table", lookup)
                    );
                }
                // A subtable the lookup has already named never applies: where it would, its first naming has.
                const std::pair<u32, u16> named(static_cast<u32>(found->offset + subtable), lookup);
                const auto lookupBegin = mKerningSubtables.begin() + static_cast<std::ptrdiff_t>(lookupStart);
                if (std::find(lookupBegin, mKerningSubtables.end(), named) != mKerningSubtables.end()) {
                    continue;
                }
                core::result<bool> checked = opentype_font_check_pair_subtable(gpos, subtable, lookup);
                if (!checked.has_value()) {
                    return std::move(checked).get_error();
                }
                if (!checked.value()) {
                    continue;
                }
                mKerningSubtables.push_back(named);
            }
        }
        return {};
    }

    core::result<void> opentype_font::parse_kern_table() {
        const font_table *found = opentype_font_find_table(mTables, opentype_tag("kern"));
        if (found == nullptr) {
            return {};
        }
        const std::span<const std::byte> kern = std::span<const std::byte>(mData).subspan(found->offset, found->length);
        // Version 0 is the Windows layout; Apple's (a 32-bit version 1.0) is not read.
        if (kern.size() < 4 || read_u16(kern, 0) != 0) {
            return {};
        }
        const u64 subtableCount = read_u16(kern, 2);
        u64 subtable = 4;
        for (u64 index = 0; index < subtableCount; ++index) {
            if (!in_range(kern, subtable, 6)) {
                return {};
            }
            const u16 coverage = read_u16(kern, subtable + 4);
            const bool horizontalPairs = (coverage >> 8) == 0 && (coverage & OPENTYPE_FONT_KERN_HORIZONTAL) != 0 &&
              (coverage & (OPENTYPE_FONT_KERN_MINIMUM | OPENTYPE_FONT_KERN_CROSS_STREAM)) == 0;
            if (!horizontalPairs) {
                const u64 length = read_u16(kern, subtable + 2);
                if (length == 0) {
                    return {};
                }
                subtable += length;
                continue;
            }
            const u64 pairCount = read_u16(kern, subtable + 6);
            const u64 pairsEnd = OPENTYPE_FONT_KERN_SUBTABLE_HEADER + pairCount * OPENTYPE_FONT_KERN_PAIR_SIZE;
            if (!in_range(kern, subtable, pairsEnd)) {
                return opentype_font_damaged_kerning("kern", "its format 0 pairs lie outside the table");
            }
            mKernPairs = static_cast<u32>(found->offset + subtable + OPENTYPE_FONT_KERN_SUBTABLE_HEADER);
            mKernPairCount = static_cast<u32>(pairCount);
            return {};
        }
        return {};
    }

    bool opentype_font::pair_adjustment(u32 subtable, u16 left, u16 right, i32 &outValue) const noexcept {
        const std::span<const std::byte> data = mData;
        const i64 leftKey = opentype_font_pair_left(data, subtable, left);
        if (leftKey < 0) {
            return false;
        }
        if (read_u16(data, subtable) == 1) {
            return opentype_font_pair_set_value(data, subtable, static_cast<u64>(leftKey), right, outValue);
        }
        const u16 secondClass = opentype_font_pair_right_class(data, subtable, right);
        if (secondClass == OPENTYPE_FONT_NO_CLASS) {
            return false;
        }
        outValue = opentype_font_class_pair_value(data, subtable, static_cast<u64>(leftKey), secondClass);
        return true;
    }
}
