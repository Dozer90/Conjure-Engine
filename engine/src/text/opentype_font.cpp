#include "conjure/text/opentype_font.h"

#include "conjure/text/byte_reader.h"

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
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Character maps

    bool format4_glyph(std::span<const std::byte> table, u64 subtable, char32_t character, u16 &outGlyph) noexcept {
        outGlyph = 0;
        if (character > 0xFFFFu) {
            return true;
        }
        const u64 segmentCount = read_u16(table, subtable + 6) >> 1;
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

        // The segment it landed on; the rasteriser keeps its index in 16 bits.
        const u64 item = static_cast<u16>((search - endCodes) >> 1);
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
        const u16 rangeOffset = read_u16(table, rangeOffsetAddress);
        if (rangeOffset == 0) {
            // idDelta, added modulo 65536.
            if (!in_range(table, deltas + item * 2, 2)) {
                return false;
            }
            outGlyph = static_cast<u16>(character + read_u16(table, deltas + item * 2));
            return true;
        }
        // stb_truetype returns the glyphIdArray entry as it is, without idDelta.
        const u64 glyphAddress = rangeOffsetAddress + rangeOffset + (character - start) * 2;
        if (!in_range(table, glyphAddress, 2)) {
            return false;
        }
        outGlyph = read_u16(table, glyphAddress);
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

    core::result<opentype_font> opentype_font::parse(std::vector<std::byte> data) {
        opentype_font font = {};
        font.mData = std::move(data);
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
            glyph = format4_glyph(map, mCharacterMap, character, found) ? found : 0u;
        }
        return glyph < mGlyphCount ? static_cast<u16>(glyph) : 0;
    }

    u16 opentype_font::advance(u16 glyph) const noexcept {
        if (glyph >= mGlyphCount || mLongMetrics == 0) {
            return 0;
        }
        // Glyphs past the long metrics share the last long advance (OpenType hmtx).
        const u64 metric = glyph < mLongMetrics ? glyph : mLongMetrics - 1u;
        return read_u16(mData, static_cast<u64>(mHorizontalMetrics) + metric * 4);
    }
}
