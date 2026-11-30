#include "conjure/testing/doctest.h"

#include "kit/text/bundled_font_support.h"
#include "kit/text/ligature_test_font.h"

#include "editor/kit/text/byte_reader.h"
#include "editor/kit/text/opentype_font.h"

#include <string>
#include <vector>

// opentype_font.h and byte_reader.h (private): the sfnt reading under the code ligatures
// (docs/design/04b_editor_widget_kit.md 3.16.2): the table directory, the metrics, the character map as stb_truetype
// selects it, and every refusal.

using namespace conjure;
using namespace conjure::editor::kit::text;
using editor_test::glyph_id;
using editor_test::ligature_glyph;

namespace {
    [[nodiscard]] usize table_record(const std::vector<std::byte> &font, std::string_view tag) {
        const usize count = read_u16(font, 4);
        for (usize index = 0; index < count; ++index) {
            const usize record = 12 + index * 16;
            if (read_u32(font, record) == opentype_tag(tag)) {
                return record;
            }
        }
        FAIL("the test font has no table ", tag);
        return 0;
    }

    void write_u16(std::vector<std::byte> &data, usize offset, u32 value) {
        data[offset] = static_cast<std::byte>((value >> 8) & 0xFFu);
        data[offset + 1] = static_cast<std::byte>(value & 0xFFu);
    }

    void write_u32(std::vector<std::byte> &data, usize offset, u32 value) {
        write_u16(data, offset, value >> 16);
        write_u16(data, offset + 2, value & 0xFFFFu);
    }

    [[nodiscard]] std::string refusal(std::vector<std::byte> bytes) {
        const core::result<opentype_font> parsed = opentype_font::parse(std::move(bytes));
        REQUIRE_FALSE(parsed.has_value());
        CHECK(parsed.get_error().is(core::error_code::INVALID_ARGUMENT));
        return std::string(parsed.get_error().message());
    }
}

TEST_SUITE("editor/kit/text/opentype_font") {
    TEST_CASE("byte_reader - big-endian reads give 0 outside the data") {
        const std::vector<std::byte> data = {std::byte{0x12}, std::byte{0x34}, std::byte{0x56}, std::byte{0x78}};
        CHECK(read_u8(data, 0) == 0x12);
        CHECK(read_u16(data, 0) == 0x1234);
        CHECK(read_u32(data, 0) == 0x12345678u);
        CHECK(read_i16(std::vector<std::byte>{std::byte{0xFF}, std::byte{0xFE}}, 0) == -2);
        CHECK(read_u8(data, 4) == 0);
        CHECK(read_u16(data, 3) == 0);
        CHECK(read_u32(data, 1) == 0);
        CHECK(in_range(data, 0, 4));
        CHECK_FALSE(in_range(data, 1, 4));
        CHECK_FALSE(in_range(data, 5, 0));
        CHECK_FALSE(in_range(data, 2, ~u64{0}));
        CHECK(opentype_tag("GSUB") == 0x47535542u);
    }

    TEST_CASE("opentype_font - parses the test font: glyphs, metrics, advances and the character map") {
        core::result<opentype_font> parsed = opentype_font::parse(editor_test::make_ligature_font());
        CONJURE_REQUIRE_OK(parsed);
        const opentype_font &font = parsed.value();
        CHECK(font.glyph_count() == glyph_id(ligature_glyph::COUNT));
        CHECK(font.metrics().unitsPerEm == 1000);
        CHECK(font.metrics().ascender == 800);
        CHECK(font.metrics().descender == -200);
        CHECK(font.metrics().line_ratio() == doctest::Approx(1.0));
        CHECK(font.glyph_for(U'-') == glyph_id(ligature_glyph::HYPHEN));
        CHECK(font.glyph_for(U'x') == glyph_id(ligature_glyph::LETTER_X));
        CHECK(font.glyph_for(U'́') == glyph_id(ligature_glyph::MARK));
        CHECK(font.glyph_for(U'b') == 0);
        CHECK(font.glyph_for(0x1F600) == 0);
        CHECK(font.advance(glyph_id(ligature_glyph::HYPHEN)) == editor_test::LIGATURE_FONT_CELL);
        CHECK(font.advance(glyph_id(ligature_glyph::BAD_WIDE)) == editor_test::LIGATURE_FONT_CELL * 2);
        CHECK(font.advance(glyph_id(ligature_glyph::COUNT)) == 0);
        CHECK_FALSE(font.table(opentype_tag("GSUB")).empty());
        CHECK(font.table(opentype_tag("kern")).empty());
        CHECK(font.data().size() == editor_test::make_ligature_font().size());
    }

    TEST_CASE("opentype_font - the bundled Fira Code maps its characters through format 4 or 12") {
        const std::filesystem::path folder = editor_test::bundled_font_folder();
        const std::filesystem::path file = editor_test::bundled_font_file(folder, "FiraCode", "Regular");
        core::result<opentype_font> parsed = opentype_font::parse(editor_test::read_file_bytes(file));
        CONJURE_REQUIRE_OK(parsed);
        const opentype_font &font = parsed.value();
        CHECK(font.glyph_count() > 1000);
        CHECK(font.metrics().unitsPerEm == 1950);
        const u16 zero = font.glyph_for(U'0');
        CHECK(zero != 0);
        CHECK(font.advance(zero) == 1200);
        CHECK(font.advance(font.glyph_for(U'-')) == 1200);
        CHECK(font.glyph_for(U'→') != 0);
        CHECK_FALSE(font.table(opentype_tag("GSUB")).empty());
    }

    TEST_CASE("opentype_font - refuses what is not a single sfnt font or does not fit") {
        const std::vector<std::byte> font = editor_test::make_ligature_font();
        SUBCASE("too short") {
            CHECK(refusal(std::vector<std::byte>(8)).find("too short") != std::string::npos);
        }
        SUBCASE("a collection") {
            std::vector<std::byte> collection = font;
            write_u32(collection, 0, opentype_tag("ttcf"));
            CHECK(refusal(collection).find("collections") != std::string::npos);
        }
        SUBCASE("not a font") {
            std::vector<std::byte> text = font;
            write_u32(text, 0, opentype_tag("text"));
            CHECK(refusal(text).find("not a TrueType") != std::string::npos);
        }
        SUBCASE("a directory cut short") {
            std::vector<std::byte> directory(font.begin(), font.begin() + 20);
            CHECK(refusal(directory).find("directory") != std::string::npos);
        }
        SUBCASE("a table outside the file") {
            std::vector<std::byte> outside = font;
            write_u32(outside, table_record(font, "glyf") + 12, 0x7FFFFFF0u);
            CHECK(refusal(outside).find("outside the file") != std::string::npos);
        }
        SUBCASE("no hmtx table") {
            std::vector<std::byte> missing = font;
            write_u32(missing, table_record(font, "hmtx"), opentype_tag("xxxx"));
            CHECK(refusal(missing).find("hmtx") != std::string::npos);
        }
        SUBCASE("no maxp table") {
            std::vector<std::byte> missing = font;
            write_u32(missing, table_record(font, "maxp"), opentype_tag("xxxx"));
            CHECK(refusal(missing).find("maxp") != std::string::npos);
        }
        SUBCASE("a damaged head table") {
            std::vector<std::byte> damaged = font;
            write_u32(damaged, table_record(font, "head") + 12, 10);
            CHECK(refusal(damaged).find("head") != std::string::npos);
        }
        SUBCASE("no character map") {
            std::vector<std::byte> missing = font;
            write_u32(missing, table_record(font, "cmap"), opentype_tag("xxxx"));
            CHECK(refusal(missing).find("cmap") != std::string::npos);
        }
        SUBCASE("a character map of another format") {
            std::vector<std::byte> other = font;
            const usize cmap = read_u32(font, table_record(font, "cmap") + 8);
            write_u16(other, cmap + 12, 6);
            CHECK(refusal(other).find("format 6") != std::string::npos);
        }
        SUBCASE("no Unicode character map") {
            std::vector<std::byte> other = font;
            const usize cmap = read_u32(font, table_record(font, "cmap") + 8);
            write_u16(other, cmap + 4, 1);  // the only record's platform: Macintosh
            CHECK(refusal(other).find("no Unicode") != std::string::npos);
        }
        SUBCASE("no glyphs") {
            std::vector<std::byte> empty = font;
            const usize maxp = read_u32(font, table_record(font, "maxp") + 8);
            write_u16(empty, maxp + 4, 0);
            CHECK(refusal(empty).find("no glyphs") != std::string::npos);
        }
    }

    TEST_CASE("read_face_metrics - the em and the line height of a font file") {
        const core::result<face_metrics> metrics = read_face_metrics(editor_test::make_ligature_font());
        CONJURE_REQUIRE_OK(metrics);
        CHECK(metrics.value().line_ratio() == doctest::Approx(1.0));
        CONJURE_CHECK_ERROR(read_face_metrics(std::vector<std::byte>(4)), core::error_code::INVALID_ARGUMENT);
        std::vector<std::byte> flat = editor_test::make_ligature_font();
        const usize hhea = read_u32(flat, table_record(flat, "hhea") + 8);
        write_u16(flat, hhea + 4, 0);
        write_u16(flat, hhea + 6, 0);
        CONJURE_CHECK_ERROR(read_face_metrics(flat), core::error_code::INVALID_ARGUMENT);
        CHECK(face_metrics{}.line_ratio() == 0.0f);
    }

    TEST_CASE("read_face_metrics - refuses an em outside the 16 to 16384 units OpenType allows") {
        const std::vector<std::byte> font = editor_test::make_ligature_font();
        const usize head = read_u32(font, table_record(font, "head") + 8);
        for (const u32 unitsPerEm : {0u, 1u, 15u, 16385u, 0xFFFFu}) {
            CAPTURE(unitsPerEm);
            std::vector<std::byte> odd = font;
            write_u16(odd, head + 18, unitsPerEm);
            const core::result<face_metrics> metrics = read_face_metrics(odd);
            REQUIRE_FALSE(metrics.has_value());
            CHECK(metrics.get_error().is(core::error_code::INVALID_ARGUMENT));
            CHECK(metrics.get_error().message().find("units per em") != std::string::npos);
            CHECK(refusal(odd).find("units per em") != std::string::npos);
        }
        for (const u32 unitsPerEm : {16u, 16384u}) {
            CAPTURE(unitsPerEm);
            std::vector<std::byte> edge = font;
            write_u16(edge, head + 18, unitsPerEm);
            const core::result<face_metrics> metrics = read_face_metrics(edge);
            CONJURE_REQUIRE_OK(metrics);
            CHECK(metrics.value().unitsPerEm == unitsPerEm);
            CONJURE_CHECK_OK(opentype_font::parse(edge));
        }
    }

    TEST_CASE("opentype_font - maps a character through format 4 exactly as stb_truetype does") {
        SUBCASE("a glyphIdArray entry is taken without its segment's idDelta") {
            // The specification adds idDelta (5) to the entry; ImGui's rasteriser does not, so '=' draws EQUAL.
            editor_test::ligature_font_options options = {};
            options.equalGlyphArrayDelta = 5;
            core::result<opentype_font> parsed = opentype_font::parse(editor_test::make_ligature_font(options));
            CONJURE_REQUIRE_OK(parsed);
            CHECK(parsed.value().glyph_for(U'=') == glyph_id(ligature_glyph::EQUAL));
            CHECK(parsed.value().glyph_for(U'-') == glyph_id(ligature_glyph::HYPHEN));
        }
        SUBCASE("zero search fields leave the search on the first segment") {
            editor_test::ligature_font_options options = {};
            options.zeroSearchFields = true;
            core::result<opentype_font> parsed = opentype_font::parse(editor_test::make_ligature_font(options));
            CONJURE_REQUIRE_OK(parsed);
            CHECK(parsed.value().glyph_for(U' ') == glyph_id(ligature_glyph::SPACE));
            CHECK(parsed.value().glyph_for(U'-') == 0);
            CHECK(parsed.value().glyph_for(U'x') == 0);
        }
        SUBCASE("a lookup that would leave the character map gives glyph 0") {
            std::vector<std::byte> font = editor_test::make_ligature_font();
            const usize cmap = read_u32(font, table_record(font, "cmap") + 8);
            write_u16(font, cmap + 12 + 12, 0x7FF0);    // rangeShift: the first step reads far past the map
            core::result<opentype_font> parsed = opentype_font::parse(font);
            CONJURE_REQUIRE_OK(parsed);
            CHECK(parsed.value().glyph_for(U'-') == 0);
        }
    }

    TEST_CASE("opentype_font - refuses a character map or advances cut short, to the byte") {
        const std::vector<std::byte> font = editor_test::make_ligature_font();
        const usize cmapRecord = table_record(font, "cmap");
        const usize cmapLength = read_u32(font, cmapRecord + 12);
        const usize subtable = read_u32(font, cmapRecord + 8) + 12;
        // The format 4 subtable starts 12 bytes into the map and ends the map: its 16 fixed bytes and 8 for each of
        // its 12 segments (U+0020 to U+0301 and the closing one).
        REQUIRE(cmapLength == 12 + 16 + 12 * 8);
        SUBCASE("format 4 segments") {
            CONJURE_CHECK_OK(opentype_font::parse(font));
            std::vector<std::byte> cut = font;
            write_u32(cut, cmapRecord + 12, static_cast<u32>(cmapLength - 1));
            CHECK(refusal(cut).find("cut short") != std::string::npos);
        }
        SUBCASE("format 12 groups") {
            // Read as format 12, the same bytes hold exactly 8 groups after the 16-byte header.
            std::vector<std::byte> fits = font;
            write_u16(fits, subtable, 12);
            write_u32(fits, subtable + 12, 8);
            CONJURE_CHECK_OK(opentype_font::parse(fits));
            std::vector<std::byte> cut = fits;
            write_u32(cut, cmapRecord + 12, static_cast<u32>(cmapLength - 1));
            CHECK(refusal(cut).find("cut short") != std::string::npos);
        }
        SUBCASE("advances") {
            // numberOfHMetrics 1: one long metric (4 bytes), then 2 bytes for every other glyph.
            const usize hhea = read_u32(font, table_record(font, "hhea") + 8);
            const usize hmtxRecord = table_record(font, "hmtx");
            const u32 needed = 4 + (glyph_id(ligature_glyph::COUNT) - 1u) * 2;
            std::vector<std::byte> fits = font;
            write_u16(fits, hhea + 34, 1);
            write_u32(fits, hmtxRecord + 12, needed);
            CONJURE_CHECK_OK(opentype_font::parse(fits));
            std::vector<std::byte> cut = fits;
            write_u32(cut, hmtxRecord + 12, needed - 1);
            CHECK(refusal(cut).find("hmtx") != std::string::npos);
            std::vector<std::byte> none = font;
            write_u16(none, hhea + 34, 0);
            CHECK(refusal(none).find("hmtx") != std::string::npos);
        }
    }

    TEST_CASE("opentype_font - moves keep the bytes and tables") {
        core::result<opentype_font> parsed = opentype_font::parse(editor_test::make_ligature_font());
        CONJURE_REQUIRE_OK(parsed);
        opentype_font moved = std::move(parsed).value();
        CHECK(moved.glyph_for(U'=') == glyph_id(ligature_glyph::EQUAL));
        opentype_font other = {};
        CHECK(other.glyph_count() == 0);
        CHECK(other.table(opentype_tag("cmap")).empty());
        other = std::move(moved);
        CHECK(other.advance(glyph_id(ligature_glyph::EQUAL)) == editor_test::LIGATURE_FONT_CELL);
    }
}
