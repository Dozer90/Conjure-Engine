#include "conjure/testing/doctest.h"

#include "ui/font_test_support.h"

#include "conjure/core/vfs/native_file_system.h"

#include <algorithm>
#include <array>
#include <span>
#include <string>
#include <string_view>
#include <utility>

using namespace conjure;

namespace {
    struct font_table {
        std::string_view tag = {};
        std::vector<std::byte> data = {};
    };

    void put_u8(std::vector<std::byte> &out, u32 value) {
        out.push_back(static_cast<std::byte>(value & 0xFFu));
    }

    void put_u16(std::vector<std::byte> &out, u32 value) {
        put_u8(out, value >> 8);
        put_u8(out, value);
    }

    void put_i16(std::vector<std::byte> &out, i32 value) {
        put_u16(out, static_cast<u32>(value) & 0xFFFFu);
    }

    void put_u32(std::vector<std::byte> &out, u32 value) {
        put_u16(out, value >> 16);
        put_u16(out, value & 0xFFFFu);
    }

    void put_tag(std::vector<std::byte> &out, std::string_view tag) {
        for (const char character : tag) {
            put_u8(out, static_cast<u8>(character));
        }
    }

    [[nodiscard]] u32 checksum(const std::vector<std::byte> &data) {
        u32 sum = 0;
        for (usize offset = 0; offset < data.size(); offset += 4) {
            u32 word = 0;
            for (usize index = 0; index < 4; ++index) {
                const usize at = offset + index;
                word = (word << 8) | (at < data.size() ? static_cast<u32>(data[at]) : 0u);
            }
            sum += word;
        }
        return sum;
    }

    /// <summary>
    /// A box from (100, 0) to (100 + width, 600): one contour of four on-curve points, coordinates as 16-bit deltas.
    /// </summary>
    void put_box_glyph(std::vector<std::byte> &glyf, i32 width) {
        put_i16(glyf, 1);           // numberOfContours
        put_i16(glyf, 100);         // xMin
        put_i16(glyf, 0);           // yMin
        put_i16(glyf, 100 + width); // xMax
        put_i16(glyf, 600);         // yMax
        put_u16(glyf, 3);           // endPtsOfContours[0]
        put_u16(glyf, 0);           // instructionLength
        for (int point = 0; point < 4; ++point) {
            put_u8(glyf, 0x01);     // on curve; x and y are signed 16-bit deltas
        }
        for (const i32 delta : {100, 0, width, 0}) {
            put_i16(glyf, delta);
        }
        for (const i32 delta : {0, 600, 0, -600}) {
            put_i16(glyf, delta);
        }
    }
}

namespace editor_test {

    std::vector<std::byte> make_test_font(u16 boxWidth, u16 advance) {
        test_font_options options = {};
        options.boxWidth = boxWidth;
        options.advance = advance;
        return make_test_font(options);
    }

    std::vector<std::byte> make_test_font(const test_font_options &options) {
        const u16 boxWidth = options.boxWidth;
        const u16 advance = options.advance;
        // Glyph 0 (.notdef) and 1 (the space) are empty; 2 to 95 are boxes. Short glyph locations hold half offsets,
        // and every glyph is an even number of bytes long.
        std::vector<std::byte> glyf = {};
        std::vector<std::byte> loca = {};
        for (u16 glyph = 0; glyph < TEST_FONT_GLYPHS; ++glyph) {
            put_u16(loca, static_cast<u32>(glyf.size() / 2));
            if (glyph >= 2) {
                put_box_glyph(glyf, boxWidth);
            }
        }
        put_u16(loca, static_cast<u32>(glyf.size() / 2));

        std::vector<std::byte> head = {};
        put_u32(head, 0x00010000u);     // version
        put_u32(head, 0x00010000u);     // fontRevision
        put_u32(head, 0);               // checksumAdjustment
        put_u32(head, 0x5F0F3CF5u);     // magicNumber
        put_u16(head, 0x000B);          // flags
        put_u16(head, 1000);            // unitsPerEm
        put_u32(head, 0);               // created
        put_u32(head, 0);
        put_u32(head, 0);               // modified
        put_u32(head, 0);
        put_i16(head, 0);               // xMin
        put_i16(head, 0);               // yMin
        put_i16(head, 100 + boxWidth);  // xMax
        put_i16(head, 800);             // yMax
        put_u16(head, 0);               // macStyle
        put_u16(head, 8);               // lowestRecPPEM
        put_i16(head, 2);               // fontDirectionHint
        put_i16(head, 0);               // indexToLocFormat: short
        put_i16(head, 0);               // glyphDataFormat

        std::vector<std::byte> hhea = {};
        put_u32(hhea, 0x00010000u);
        put_i16(hhea, 800);             // ascender
        put_i16(hhea, -200);            // descender
        put_i16(hhea, 0);               // lineGap
        put_u16(hhea, advance);         // advanceWidthMax
        put_i16(hhea, 0);               // minLeftSideBearing
        put_i16(hhea, 0);               // minRightSideBearing
        put_i16(hhea, 100 + boxWidth);  // xMaxExtent
        put_i16(hhea, 1);               // caretSlopeRise
        put_i16(hhea, 0);               // caretSlopeRun
        put_i16(hhea, 0);               // caretOffset
        for (int reserved = 0; reserved < 4; ++reserved) {
            put_i16(hhea, 0);
        }
        put_i16(hhea, 0);               // metricDataFormat
        put_u16(hhea, TEST_FONT_GLYPHS);    // numberOfHMetrics

        std::vector<std::byte> hmtx = {};
        for (u16 glyph = 0; glyph < TEST_FONT_GLYPHS; ++glyph) {
            put_u16(hmtx, advance);     // advanceWidth
            put_i16(hmtx, glyph >= 2 ? 100 : 0);
        }

        std::vector<std::byte> maxp = {};
        put_u32(maxp, 0x00005000u);     // version 0.5: the glyph count only
        put_u16(maxp, TEST_FONT_GLYPHS);

        // A Windows Unicode BMP subtable of format 4: U+0020 to U+007E to glyphs 1 to 95, and the closing segment;
        // with format 12 groups, a Windows Unicode full-repertoire subtable of format 12 after it.
        const bool withFormat12 = !options.format12Groups.empty();
        const u32 recordCount = withFormat12 ? 2u : 1u;
        const u32 format4Offset = 4u + recordCount * 8u;
        std::vector<std::byte> cmap = {};
        put_u16(cmap, 0);               // version
        put_u16(cmap, recordCount);     // numTables
        put_u16(cmap, 3);               // platform: Windows
        put_u16(cmap, 1);               // encoding: Unicode BMP
        put_u32(cmap, format4Offset);   // the subtable's offset
        if (withFormat12) {
            put_u16(cmap, 3);           // platform: Windows
            put_u16(cmap, 10);          // encoding: Unicode full repertoire
            put_u32(cmap, format4Offset + 32u);
        }
        put_u16(cmap, 4);               // format
        put_u16(cmap, 32);              // length
        put_u16(cmap, 0);               // language
        put_u16(cmap, 4);               // segCountX2
        put_u16(cmap, 4);               // searchRange
        put_u16(cmap, 1);               // entrySelector
        put_u16(cmap, 0);               // rangeShift
        put_u16(cmap, 0x7E);            // endCode
        put_u16(cmap, 0xFFFF);
        put_u16(cmap, 0);               // reservedPad
        put_u16(cmap, 0x20);            // startCode
        put_u16(cmap, 0xFFFF);
        put_u16(cmap, (1u - 0x20u) & 0xFFFFu);  // idDelta: U+0020 to glyph 1
        put_u16(cmap, 1);
        put_u16(cmap, 0);               // idRangeOffset
        put_u16(cmap, 0);
        if (withFormat12) {
            const u32 groupCount = static_cast<u32>(options.format12Groups.size());
            put_u16(cmap, 12);          // format
            put_u16(cmap, 0);           // reserved
            put_u32(cmap, 16u + groupCount * 12u);  // length
            put_u32(cmap, 0);           // language
            put_u32(cmap, groupCount);
            for (const test_font_group &group : options.format12Groups) {
                put_u32(cmap, group.first);
                put_u32(cmap, group.last);
                put_u32(cmap, group.startGlyph);
            }
        }

        // The tables in tag order, each at a four-byte boundary after the directory.
        std::array<font_table, 7> tables = {
            font_table{"cmap", std::move(cmap)},
            font_table{"glyf", std::move(glyf)},
            font_table{"head", std::move(head)},
            font_table{"hhea", std::move(hhea)},
            font_table{"hmtx", std::move(hmtx)},
            font_table{"loca", std::move(loca)},
            font_table{"maxp", std::move(maxp)},
        };
        std::vector<std::byte> font = {};
        put_u32(font, 0x00010000u);     // sfnt version: TrueType outlines
        put_u16(font, static_cast<u32>(tables.size()));
        put_u16(font, 64);              // searchRange: 16 * 4
        put_u16(font, 2);               // entrySelector
        put_u16(font, static_cast<u32>(tables.size()) * 16u - 64u);
        u32 offset = 12 + static_cast<u32>(tables.size()) * 16u;
        for (const font_table &table : tables) {
            put_tag(font, table.tag);
            put_u32(font, checksum(table.data));
            put_u32(font, offset);
            put_u32(font, static_cast<u32>(table.data.size()));
            offset += (static_cast<u32>(table.data.size()) + 3u) & ~3u;
        }
        for (const font_table &table : tables) {
            font.insert(font.end(), table.data.begin(), table.data.end());
            while (font.size() % 4 != 0) {
                put_u8(font, 0);
            }
        }
        return font;
    }

    void write_test_font(const std::filesystem::path &file, u16 boxWidth, u16 advance) {
        write_bytes(file, make_test_font(boxWidth, advance));
    }

    void write_test_font(const std::filesystem::path &file, const test_font_options &options) {
        write_bytes(file, make_test_font(options));
    }

    void write_bytes(const std::filesystem::path &file, const std::vector<std::byte> &bytes) {
        core::vfs::native_file_system folder(file.parent_path());
        const std::u8string name = file.filename().u8string();
        CONJURE_REQUIRE_OK(folder.write_file(std::string(name.begin(), name.end()), std::span(bytes)));
    }
}
