#include "conjure/testing/doctest.h"

#include "conjure/testing/truetype_builder.h"

#include "conjure/core/types.h"

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// truetype_builder.h (docs/design/19_ui_system.md 21.1): the hand-built test font moved from the kit's typography
// tests. The hashes pinned here are the ones the kit's builder gave before the move, so the fonts every kit test reads
// kept their bytes; the outline glyphs, the 'kern' table and the GPOS table are opt-in and checked by reading the
// tables back.

using namespace conjure;
using namespace conjure::testing;

namespace {
    /// <summary>
    /// FNV-1a over the bytes.
    /// </summary>
    u64 fnv1a(const std::vector<std::byte> &bytes) {
        u64 hash = 0xCBF29CE484222325ull;
        for (const std::byte value : bytes) {
            hash ^= static_cast<u64>(value);
            hash *= 0x100000001B3ull;
        }
        return hash;
    }

    u32 read_u16(const std::vector<std::byte> &bytes, usize offset) {
        REQUIRE(offset + 2 <= bytes.size());
        return (static_cast<u32>(bytes[offset]) << 8) | static_cast<u32>(bytes[offset + 1]);
    }

    i32 read_i16(const std::vector<std::byte> &bytes, usize offset) {
        const u32 value = read_u16(bytes, offset);
        return value >= 0x8000u ? static_cast<i32>(value) - 0x10000 : static_cast<i32>(value);
    }

    u32 read_u32(const std::vector<std::byte> &bytes, usize offset) {
        return (read_u16(bytes, offset) << 16) | read_u16(bytes, offset + 2);
    }

    /// <summary>
    /// The four-character tag at 'offset'.
    /// </summary>
    std::string_view tag_at(const std::vector<std::byte> &bytes, usize offset) {
        REQUIRE(offset + 4 <= bytes.size());
        return std::string_view(reinterpret_cast<const char *>(bytes.data() + offset), 4);
    }

    /// <summary>
    /// A table's place in the font, from the table directory; length 0 when the font has no such table.
    /// </summary>
    struct table_place {
        usize offset = 0;
        usize length = 0;
    };

    table_place find_table(const std::vector<std::byte> &font, std::string_view tag) {
        const u32 count = read_u16(font, 4);
        for (u32 index = 0; index < count; ++index) {
            const usize record = 12 + static_cast<usize>(index) * 16;
            REQUIRE(record + 16 <= font.size());
            const std::string_view name(reinterpret_cast<const char *>(font.data() + record), 4);
            if (name == tag) {
                return table_place{read_u32(font, record + 8), read_u32(font, record + 12)};
            }
        }
        return {};
    }

    /// <summary>
    /// A table's bytes; empty when the font has no such table.
    /// </summary>
    std::vector<std::byte> table_bytes(const std::vector<std::byte> &font, std::string_view tag) {
        const table_place place = find_table(font, tag);
        REQUIRE(place.offset + place.length <= font.size());
        const std::span<const std::byte> bytes = std::span(font).subspan(place.offset, place.length);
        return std::vector<std::byte>(bytes.begin(), bytes.end());
    }

    /// <summary>
    /// Where a glyph's outline starts in the font (long loca offsets, as the builder writes them).
    /// </summary>
    usize glyph_offset(const std::vector<std::byte> &font, u16 glyph) {
        const table_place loca = find_table(font, "loca");
        const table_place glyf = find_table(font, "glyf");
        REQUIRE(loca.length >= (static_cast<usize>(glyph) + 1) * 4);
        return glyf.offset + read_u32(font, loca.offset + static_cast<usize>(glyph) * 4);
    }
}

TEST_SUITE("testing/truetype_builder") {
    TEST_CASE("make_ligature_font - the default font keeps the bytes it had in the kit's tests") {
        const std::vector<std::byte> font = make_ligature_font();
        CHECK(font.size() == 1600);
        CHECK(fnv1a(font) == 0x27D3800EE96DCEF9ull);
        CHECK(find_table(font, "kern").length == 0);
        CHECK(read_u16(font, find_table(font, "maxp").offset + 4) == glyph_id(ligature_glyph::COUNT));
    }

    TEST_CASE("make_ligature_font - every option the kit's tests use keeps its bytes") {
        ligature_font_options extras = {};
        extras.extraGlyphs = 3;
        extras.extraGlyphsInked = true;
        extras.tildeGlyph = 5;
        extras.zeroSearchFields = true;
        CHECK(fnv1a(make_ligature_font(extras)) == 0xD605671695CDD38Bull);

        ligature_font_options bare = {};
        bare.withGsub = false;
        bare.withGdef = false;
        bare.equalGlyphArrayDelta = 2;
        CHECK(fnv1a(make_ligature_font(bare)) == 0x03311C3CE4CD4ABEull);

        ligature_font_options wide = {};
        wide.calt.wideAlternate = true;
        CHECK(fnv1a(make_ligature_font(wide)) == 0x8B9C3BF3ED519743ull);

        std::vector<std::byte> moved = make_ligature_font();
        set_glyph_box(moved, 3, -50, 0, 400, 700);
        CHECK(fnv1a(moved) == 0x8B1D258B4CA2C69Cull);
    }

    TEST_CASE("build_gsub - the standard calt, the generations chain and GDEF keep their bytes") {
        standard_calt_options options = {};
        options.wideAlternate = true;
        options.unsupportedLookup = true;
        CHECK(fnv1a(build_gsub(make_standard_calt(options))) == 0x5EF067408C073BF6ull);
        CHECK(fnv1a(build_chained_generations_gsub(5)) == 0xF71D56CA92720E0Aull);
        CHECK(fnv1a(build_gdef()) == 0xA2E7A60E32801365ull);
    }

    TEST_CASE("make_ligature_font - outline glyphs follow the named and extra ones: a ring with a hole, a triangle") {
        ligature_font_options options = {};
        options.extraGlyphs = 2;
        options.outlineGlyphs = true;
        const std::vector<std::byte> font = make_ligature_font(options);
        const u16 ring = outline_glyph_id(options, outline_glyph::RING);
        const u16 triangle = outline_glyph_id(options, outline_glyph::TRIANGLE);
        CHECK(ring == glyph_id(ligature_glyph::COUNT) + 2);
        CHECK(triangle == ring + 1);
        CHECK(read_u16(font, find_table(font, "maxp").offset + 4) == triangle + 1u);

        // The ring: two contours of eight points, ending at points 7 and 15, on-curve and control points alternating.
        const usize ringAt = glyph_offset(font, ring);
        CHECK(read_i16(font, ringAt) == 2);
        CHECK(read_i16(font, ringAt + 2) == 50);         // xMin
        CHECK(read_i16(font, ringAt + 4) == 50);         // yMin
        CHECK(read_i16(font, ringAt + 6) == 550);        // xMax
        CHECK(read_i16(font, ringAt + 8) == 550);        // yMax
        CHECK(read_u16(font, ringAt + 10) == 7);
        CHECK(read_u16(font, ringAt + 12) == 15);
        CHECK(read_u16(font, ringAt + 14) == 0);         // no instructions
        for (usize point = 0; point < 16; ++point) {
            CAPTURE(point);
            CHECK(static_cast<u32>(font[ringAt + 16 + point]) == (point % 2 == 0 ? 1u : 0u));
        }

        // The triangle: one contour of three on-curve points.
        const usize triangleAt = glyph_offset(font, triangle);
        CHECK(read_i16(font, triangleAt) == 1);
        CHECK(read_u16(font, triangleAt + 10) == 2);
        CHECK(glyph_offset(font, triangle + 1) - triangleAt == 10 + 2 + 2 + 3 + 3 * 2 * 2);

        // Both one cell wide in hmtx, bearings at their left edges.
        const usize hmtx = find_table(font, "hmtx").offset;
        CHECK(read_u16(font, hmtx + static_cast<usize>(ring) * 4) == LIGATURE_FONT_CELL);
        CHECK(read_i16(font, hmtx + static_cast<usize>(ring) * 4 + 2) == 50);
        CHECK(read_i16(font, hmtx + static_cast<usize>(triangle) * 4 + 2) == 100);

        ligature_font_options alone = {};
        alone.outlineGlyphs = true;
        CHECK(fnv1a(make_ligature_font(alone)) == 0x0EBC0789A118BCF9ull);
    }

    TEST_CASE("make_ligature_font - overlap glyphs follow the outline ones, mapped from '+', '@' and '#'") {
        ligature_font_options options = {};
        options.overlapGlyphs = true;
        CHECK(overlap_glyph_id(options, overlap_glyph::CROSS) == glyph_id(ligature_glyph::COUNT));
        options.outlineGlyphs = true;
        const std::vector<std::byte> font = make_ligature_font(options);
        const u16 cross = overlap_glyph_id(options, overlap_glyph::CROSS);
        const u16 dot = overlap_glyph_id(options, overlap_glyph::DOT_IN_RING);
        const u16 crossInRing = overlap_glyph_id(options, overlap_glyph::CROSS_IN_RING);
        CHECK(cross == outline_glyph_id(options, outline_glyph::TRIANGLE) + 1);
        CHECK(read_u16(font, find_table(font, "maxp").offset + 4) == crossInRing + 1u);

        // The cross: two contours of four points, 50 to 550 each way.
        const usize crossAt = glyph_offset(font, cross);
        CHECK(read_i16(font, crossAt) == 2);
        CHECK(read_i16(font, crossAt + 2) == 50);
        CHECK(read_i16(font, crossAt + 4) == 50);
        CHECK(read_i16(font, crossAt + 6) == 550);
        CHECK(read_i16(font, crossAt + 8) == 550);
        CHECK(read_u16(font, crossAt + 10) == 3);
        CHECK(read_u16(font, crossAt + 12) == 7);
        // The ring's two contours, then the square, or the two bars.
        CHECK(read_i16(font, glyph_offset(font, dot)) == 3);
        CHECK(read_i16(font, glyph_offset(font, crossInRing)) == 4);

        // One more segment of the character map, 8 bytes, for each character.
        options.overlapGlyphs = false;
        const std::vector<std::byte> plain = make_ligature_font(options);
        CHECK(find_table(font, "cmap").length == find_table(plain, "cmap").length + 3 * 8);
    }

    TEST_CASE("make_ligature_font - stress glyphs come last, mapped from '$' and '%'") {
        ligature_font_options options = {};
        options.stressGlyphs = true;
        CHECK(stress_glyph_id(options, stress_glyph::ZIGZAG) == glyph_id(ligature_glyph::COUNT));
        options.overlapGlyphs = true;
        const std::vector<std::byte> font = make_ligature_font(options);
        const u16 zigzag = stress_glyph_id(options, stress_glyph::ZIGZAG);
        const u16 boxes = stress_glyph_id(options, stress_glyph::BOXES);
        CHECK(zigzag == overlap_glyph_id(options, overlap_glyph::CROSS_IN_RING) + 1);
        CHECK(read_u16(font, find_table(font, "maxp").offset + 4) == boxes + 1u);

        const usize zigzagAt = glyph_offset(font, zigzag);
        CHECK(read_i16(font, zigzagAt) == 1);
        CHECK(read_i16(font, zigzagAt + 6) == 14998);
        CHECK(read_i16(font, zigzagAt + 8) == 15000);
        CHECK(read_u16(font, zigzagAt + 10) == 13999);
        const usize boxesAt = glyph_offset(font, boxes);
        CHECK(read_i16(font, boxesAt) == 4000);
        CHECK(read_i16(font, boxesAt + 6) == 15100);
        CHECK(read_i16(font, boxesAt + 8) == 15060);
        CHECK(read_u16(font, boxesAt + 10 + 2 * 3999) == 15999);
    }

    TEST_CASE("build_kern - a version 0 table with one format 0 subtable, its pairs sorted") {
        const std::vector<std::byte> table = build_kern({{9, 7, -40}, {7, 9, -80}, {8, 8, 20}});
        REQUIRE(table.size() == 4 + 14 + 3 * 6);
        CHECK(read_u16(table, 0) == 0);              // version
        CHECK(read_u16(table, 2) == 1);              // nTables
        CHECK(read_u16(table, 6) == 14 + 3 * 6);     // subtable length
        CHECK(read_u16(table, 8) == 0x0001);         // horizontal, format 0
        CHECK(read_u16(table, 10) == 3);             // nPairs
        CHECK(read_u16(table, 12) == 12);            // searchRange: 2 pairs of 6 bytes
        CHECK(read_u16(table, 14) == 1);             // entrySelector
        CHECK(read_u16(table, 16) == 6);             // rangeShift
        CHECK(read_u16(table, 18) == 7);
        CHECK(read_u16(table, 20) == 9);
        CHECK(read_i16(table, 22) == -80);
        CHECK(read_u16(table, 24) == 8);
        CHECK(read_u16(table, 30) == 9);
        CHECK(read_i16(table, 34) == -40);

        const std::vector<std::byte> empty = build_kern({});
        CHECK(empty.size() == 18);
        CHECK(read_u16(empty, 12) == 0);
        CHECK(read_u16(empty, 16) == 0);
    }

    TEST_CASE("make_ligature_font - kernPairs adds a 'kern' table of them, other tables unchanged") {
        ligature_font_options options = {};
        options.outlineGlyphs = true;
        options.kernPairs = standard_kern_pairs(options);
        REQUIRE(options.kernPairs.size() == 4);
        CHECK(options.kernPairs.back().left == outline_glyph_id(options, outline_glyph::TRIANGLE));
        const std::vector<std::byte> font = make_ligature_font(options);
        const table_place kern = find_table(font, "kern");
        REQUIRE(kern.length == 4 + 14 + 4 * 6);
        CHECK(read_u16(font, kern.offset + 10) == 4);
        CHECK(read_u16(font, kern.offset + 12) == 24);
        CHECK(read_u16(font, kern.offset + 14) == 2);
        CHECK(read_u16(font, kern.offset + 16) == 0);
        CHECK(fnv1a(font) == 0xE080F39B22A89D62ull);

        // Without outline glyphs the standard pairs leave out the triangle's.
        ligature_font_options plain = {};
        plain.kernPairs = standard_kern_pairs(plain);
        CHECK(plain.kernPairs.size() == 3);
        const std::vector<std::byte> plainFont = make_ligature_font(plain);
        CHECK(fnv1a(plainFont) == 0x0E1F512C1B907FADull);
        const table_place glyf = find_table(plainFont, "glyf");
        const std::vector<std::byte> unkerned = make_ligature_font();
        CHECK(glyf.length == find_table(unkerned, "glyf").length);
    }

    TEST_CASE("make_ligature_font - extraCharacters adds segments and nameRecords a format 0 'name' table") {
        ligature_font_options options = {};
        options.extraCharacters = {{u'\u00E9', glyph_id(ligature_glyph::LETTER_A)}};
        options.nameRecords = {
          test_name_record{.platform = 1, .encoding = 0, .language = 0, .nameId = 1, .text = u"Mac"},
          test_name_record{.nameId = 16, .text = u"Wi"},
        };
        const std::vector<std::byte> font = make_ligature_font(options);
        const std::vector<std::byte> plain = make_ligature_font();
        CHECK(find_table(font, "cmap").length == find_table(plain, "cmap").length + 8);
        CHECK(find_table(plain, "name").length == 0);

        // Two 12-byte records after the 6-byte header, then "Mac" one byte a character and "Wi" in UTF-16.
        const table_place name = find_table(font, "name");
        REQUIRE(name.length == 6 + 2 * 12 + 3 + 4);
        CHECK(read_u16(font, name.offset) == 0);
        CHECK(read_u16(font, name.offset + 2) == 2);
        CHECK(read_u16(font, name.offset + 4) == 30);
        CHECK(read_u16(font, name.offset + 6) == 1);
        CHECK(read_u16(font, name.offset + 6 + 8) == 3);
        CHECK(read_u16(font, name.offset + 6 + 10) == 0);
        CHECK(read_u16(font, name.offset + 18) == 3);
        CHECK(read_u16(font, name.offset + 18 + 4) == 0x0409);
        CHECK(read_u16(font, name.offset + 18 + 6) == 16);
        CHECK(read_u16(font, name.offset + 18 + 8) == 4);
        CHECK(read_u16(font, name.offset + 18 + 10) == 3);
        CHECK(tag_at(font, name.offset + 30).substr(0, 3) == "Mac");
        CHECK(read_u16(font, name.offset + 33) == u'W');
        CHECK(read_u16(font, name.offset + 35) == u'i');
    }

    TEST_CASE("make_ligature_font - extraTables adds tables in tag order and leaves the others as they are") {
        ligature_font_options options = {};
        const std::vector<std::byte> content = {std::byte{1}, std::byte{2}, std::byte{3}};
        options.extraTables = {{"zzzz", content}, {"fvar", content}};
        const std::vector<std::byte> plain = make_ligature_font();
        const std::vector<std::byte> font = make_ligature_font(options);
        CHECK(table_bytes(font, "fvar") == content);
        CHECK(table_bytes(font, "zzzz") == content);
        const u32 count = read_u16(font, 4);
        CHECK(count == read_u16(plain, 4) + 2);
        std::string previous = {};
        for (u32 index = 0; index < count; ++index) {
            const std::string tag(tag_at(font, 12 + static_cast<usize>(index) * 16));
            CAPTURE(tag);
            CHECK(previous < tag);
            previous = tag;
            if (tag != "fvar" && tag != "zzzz") {
                CHECK(table_bytes(font, tag) == table_bytes(plain, tag));
            }
        }
    }

    TEST_CASE("make_ligature_font - cffOutlines makes an OTTO font whose 'CFF ' table replaces 'glyf' and 'loca'") {
        ligature_font_options options = {};
        options.cffOutlines = true;
        const std::vector<std::byte> plain = make_ligature_font();
        const std::vector<std::byte> font = make_ligature_font(options);
        CHECK(tag_at(font, 0) == "OTTO");
        CHECK(find_table(font, "glyf").length == 0);
        CHECK(find_table(font, "loca").length == 0);
        CHECK(table_bytes(font, "cmap") == table_bytes(plain, "cmap"));
        CHECK(table_bytes(font, "hmtx") == table_bytes(plain, "hmtx"));
        CHECK(table_bytes(font, "maxp") == table_bytes(plain, "maxp"));

        // The header, then the index of one name: a count, the size of its offsets, two offsets and 11 letters.
        const std::vector<std::byte> cff = table_bytes(font, "CFF ");
        REQUIRE(cff.size() > 64);
        CHECK(read_u32(cff, 0) == 0x01000404u);
        CHECK(read_u16(cff, 4) == 1);
        CHECK(read_u32(cff, 7) == 1);
        CHECK(read_u32(cff, 11) == 12);
        CHECK(tag_at(cff, 15) == "Conj");
        // The top dictionary: the place of the outlines (29, four bytes, 17), then the private dictionary's.
        REQUIRE(cff[37] == std::byte{29});
        CHECK(cff[42] == std::byte{17});
        CHECK(cff[53] == std::byte{18});
        const usize outlines = read_u32(cff, 38);
        const u32 glyphs = read_u16(plain, find_table(plain, "maxp").offset + 4);
        CHECK(read_u16(cff, outlines) == glyphs);
        // The first outline (the missing glyph's box): move to (100, 0), then three lines, then the end.
        const usize first = outlines + 3 + (static_cast<usize>(glyphs) + 1) * 4;
        CHECK(cff[first] == std::byte{28});
        CHECK(read_u16(cff, first + 1) == 100);
        CHECK(read_u16(cff, first + 4) == 0);
        CHECK(cff[first + 6] == std::byte{21});
        CHECK(cff[first + 25] == std::byte{5});
        CHECK(cff[first + 26] == std::byte{14});
        CHECK(read_u32(cff, outlines + 7) == 28);
    }

    TEST_CASE("make_ligature_font - cffCidKeyed gives the 'CFF ' table two font dictionaries, chosen by glyph") {
        ligature_font_options options = {};
        options.cffOutlines = true;
        options.cffCidKeyed = true;
        const std::vector<std::byte> font = make_ligature_font(options);
        CHECK(tag_at(font, 0) == "OTTO");
        const std::vector<std::byte> cff = table_bytes(font, "CFF ");
        REQUIRE(cff.size() > 150);
        // The top dictionary: strings 391 and 392 and 0, then the operator 12 30.
        CHECK(read_u16(cff, 37) == 0xF81Bu);
        CHECK(read_u16(cff, 39) == 0xF81Cu);
        CHECK(cff[41] == std::byte{139});
        CHECK(read_u16(cff, 42) == 0x0C1Eu);
        // The font box: -500 and -200, 1100 and 800, then its operator.
        CHECK(read_u16(cff, 44) == 0xFC88u);
        CHECK(read_u16(cff, 46) == 0xFB5Cu);
        CHECK(read_u16(cff, 48) == 0xFAE0u);
        CHECK(read_u16(cff, 50) == 0xF9B4u);
        CHECK(cff[52] == std::byte{5});

        // The dictionary's last operators place the outlines, the font dictionaries and the choice between them.
        const usize end = 37 + read_u32(cff, 33) - 1;
        REQUIRE(end > 30);
        REQUIRE(end < cff.size());
        CHECK(read_u16(cff, end - 2) == 0x0C25u);
        const usize select = read_u32(cff, end - 6);
        CHECK(read_u16(cff, end - 9) == 0x0C24u);
        const usize dictionaries = read_u32(cff, end - 13);
        CHECK(cff[end - 15] == std::byte{17});
        const usize outlines = read_u32(cff, end - 19);
        const u32 glyphs = read_u16(font, find_table(font, "maxp").offset + 4);
        CHECK(read_u16(cff, outlines) == glyphs);
        CHECK(read_u16(cff, dictionaries) == 2);
        CHECK(cff[select] == std::byte{3});
        CHECK(read_u16(cff, select + 6) == glyphs / 2);
        CHECK(cff[select + 8] == std::byte{1});
        CHECK(read_u16(cff, select + 9) == glyphs);
        // The last outline calls the second dictionary's last subroutine: a number and the operator 10.
        CHECK(cff[select + 11 + 3 + (static_cast<usize>(glyphs) + 1) * 4] == std::byte{28});
        CHECK(cff[dictionaries - 1] == std::byte{10});
    }

    TEST_CASE("pair_format1 - one pair set per left glyph, the value in the first record's XAdvance") {
        const std::vector<std::byte> subtable = pair_format1({{9, 7, -40}, {7, 9, -80}, {7, 8, 20}});
        CHECK(read_u16(subtable, 0) == 1);                  // format
        CHECK(read_u16(subtable, 4) == VALUE_X_ADVANCE);    // valueFormat1
        CHECK(read_u16(subtable, 6) == 0);                  // valueFormat2
        REQUIRE(read_u16(subtable, 8) == 2);                // pairSetCount: glyphs 7 and 9
        const usize first = read_u16(subtable, 10);
        REQUIRE(read_u16(subtable, first) == 2);
        CHECK(read_u16(subtable, first + 2) == 8);          // sorted by the second glyph
        CHECK(read_i16(subtable, first + 4) == 20);
        CHECK(read_u16(subtable, first + 6) == 9);
        CHECK(read_i16(subtable, first + 8) == -80);
        const usize second = read_u16(subtable, 12);
        REQUIRE(read_u16(subtable, second) == 1);
        CHECK(read_i16(subtable, second + 4) == -40);
        const usize coverage = read_u16(subtable, 2);
        CHECK(read_u16(subtable, coverage) == 1);
        CHECK(read_u16(subtable, coverage + 2) == 2);
        CHECK(read_u16(subtable, coverage + 4) == 7);
        CHECK(read_u16(subtable, coverage + 6) == 9);

        // Placement fields before the advance and a second record hold the other-field value.
        const std::vector<std::byte> wide =
          pair_format1({{7, 9, -80}}, VALUE_X_PLACEMENT | VALUE_X_ADVANCE, VALUE_Y_ADVANCE);
        const usize set = read_u16(wide, 10);
        CHECK(read_i16(wide, set + 4) == PAIR_OTHER_FIELD_VALUE);
        CHECK(read_i16(wide, set + 6) == -80);
        CHECK(read_i16(wide, set + 8) == PAIR_OTHER_FIELD_VALUE);
    }

    TEST_CASE("pair_format2 - class definitions and one record per class pair, row by row") {
        test_pair_classes classes = {};
        classes.coverage = {7, 9};
        classes.first = test_class_definition{.format = 1, .first = 7, .classes = {1, 0, 2}};
        classes.second = test_class_definition{.format = 2, .ranges = {{8, 9, 1}}};
        classes.class1Count = 3;
        classes.class2Count = 2;
        classes.xAdvances = {0, 1, 2, 3, 4, -50};
        const std::vector<std::byte> subtable = pair_format2(classes);
        CHECK(read_u16(subtable, 0) == 2);
        CHECK(read_u16(subtable, 12) == 3);
        CHECK(read_u16(subtable, 14) == 2);
        for (usize index = 0; index < 6; ++index) {
            CHECK(read_i16(subtable, 16 + index * 2) == classes.xAdvances[index]);
        }
        const usize first = read_u16(subtable, 8);
        CHECK(read_u16(subtable, first) == 1);
        CHECK(read_u16(subtable, first + 2) == 7);
        CHECK(read_u16(subtable, first + 4) == 3);
        const usize second = read_u16(subtable, 10);
        CHECK(read_u16(subtable, second) == 2);
        CHECK(read_u16(subtable, second + 6) == 9);
    }

    TEST_CASE("build_gpos - the GSUB layout with type 9 extension subtables, and the gpos option adds the table") {
        test_gsub table = {};
        table.feature = "kern";
        table.lookups.push_back(test_lookup{.type = 2, .subtables = {pair_format1({{7, 9, -80}})}});
        table.lookups.push_back(
          test_lookup{.type = 2, .subtables = {pair_format1({{9, 7, -40}})}, .viaExtension = true}
        );
        table.featureLookups = {0, 1};
        const std::vector<std::byte> gpos = build_gpos(table);
        const usize lookupList = read_u16(gpos, 8);
        REQUIRE(read_u16(gpos, lookupList) == 2);
        CHECK(read_u16(gpos, lookupList + read_u16(gpos, lookupList + 2)) == 2);
        const usize extensionLookup = lookupList + read_u16(gpos, lookupList + 4);
        CHECK(read_u16(gpos, extensionLookup) == 9);
        const usize extension = extensionLookup + read_u16(gpos, extensionLookup + 6);
        CHECK(read_u16(gpos, extension) == 1);
        CHECK(read_u16(gpos, extension + 2) == 2);
        CHECK(read_u32(gpos, extension + 4) == 8);

        // The same table as GSUB differs only in the extension lookup's type.
        std::vector<std::byte> gsub = build_gsub(table);
        REQUIRE(gsub.size() == gpos.size());
        CHECK(read_u16(gsub, extensionLookup) == 7);
        gsub[extensionLookup + 1] = std::byte{9};
        CHECK(gsub == gpos);

        ligature_font_options options = {};
        options.gpos = gpos;
        const std::vector<std::byte> font = make_ligature_font(options);
        const table_place placed = find_table(font, "GPOS");
        REQUIRE(placed.length == gpos.size());
        CHECK(std::vector<std::byte>(font.begin() + static_cast<std::ptrdiff_t>(placed.offset),
                font.begin() + static_cast<std::ptrdiff_t>(placed.offset + placed.length)) == gpos);
        CHECK(find_table(font, "glyf").length == find_table(make_ligature_font(), "glyf").length);
    }

    TEST_CASE("build_gpos - a second script's default language system enables a second feature of its own") {
        test_gsub table = {};
        table.feature = "mark";
        table.lookups.push_back(test_lookup{.type = 2, .subtables = {pair_format1({{7, 9, -80}})}});
        table.lookups.push_back(test_lookup{.type = 2, .subtables = {pair_format1({{9, 7, -40}})}});
        table.featureLookups = {0};
        table.secondScript = "latn";
        table.secondFeatureLookups = {1, 0};
        const std::vector<std::byte> gpos = build_gpos(table);

        const usize scriptList = read_u16(gpos, 4);
        REQUIRE(read_u16(gpos, scriptList) == 2);
        CHECK(tag_at(gpos, scriptList + 2) == "DFLT");
        CHECK(tag_at(gpos, scriptList + 8) == "latn");
        const usize featureList = read_u16(gpos, 6);
        REQUIRE(read_u16(gpos, featureList) == 2);
        CHECK(tag_at(gpos, featureList + 2) == "mark");
        CHECK(tag_at(gpos, featureList + 8) == "kern");
        for (const usize record : {usize{0}, usize{1}}) {
            CAPTURE(record);
            // Each script's default language system lists one feature: the one of its own index.
            const usize script = scriptList + read_u16(gpos, scriptList + 2 + record * 6 + 4);
            const usize language = script + read_u16(gpos, script);
            CHECK(read_u16(gpos, language + 2) == 0xFFFF);
            REQUIRE(read_u16(gpos, language + 4) == 1);
            CHECK(read_u16(gpos, language + 6) == record);
        }
        const usize secondFeature = featureList + read_u16(gpos, featureList + 2 + 6 + 4);
        REQUIRE(read_u16(gpos, secondFeature + 2) == 2);
        CHECK(read_u16(gpos, secondFeature + 4) == 1);
        CHECK(read_u16(gpos, secondFeature + 6) == 0);

        // Without a second script the table is the one-script layout.
        table.secondScript = {};
        const std::vector<std::byte> single = build_gpos(table);
        CHECK(read_u16(single, read_u16(single, 4)) == 1);
        CHECK(read_u16(single, read_u16(single, 6)) == 1);
    }
}
