#include "conjure/testing/doctest.h"

#include "conjure/testing/truetype_builder.h"

#include "conjure/text/byte_reader.h"
#include "conjure/text/opentype_font.h"

#include "conjure/core/vfs/native_file_system.h"

#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// opentype_font.h (docs/design/19_ui_system.md 3.1; moved with its cases from the editor kit's tests, 04b 3.16.2): the
// sfnt reading under the kit's code ligatures, on the hand-built test font (truetype_builder.h): the table directory,
// the metrics, the character map as stb_truetype selects it, kerning (GPOS pair adjustment, else the legacy 'kern'
// table; 12.1.5), and every refusal; and the kerning of the engine font, installed beside the executable. The case
// that reads the bundled Fira Code stays with the editor's tests, which install it (test_font_loader.cpp).

using namespace conjure;
using namespace conjure::text;
using testing::glyph_id;
using testing::ligature_glyph;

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

    constexpr u16 GLYPH_A = glyph_id(ligature_glyph::LETTER_A);
    constexpr u16 GLYPH_ZERO = glyph_id(ligature_glyph::DIGIT_ZERO);
    constexpr u16 GLYPH_X = glyph_id(ligature_glyph::LETTER_X);
    constexpr u16 GLYPH_PERIOD = glyph_id(ligature_glyph::PERIOD);

    /// <summary>
    /// A GPOS table whose 'kern' feature lists 'featureLookups' of these lookups.
    /// </summary>
    [[nodiscard]] std::vector<std::byte> kern_gpos(
      std::vector<testing::test_lookup> lookups,
      std::vector<u16> featureLookups,
      std::string_view script = "DFLT"
    ) {
        testing::test_gsub table = {};
        table.lookups = std::move(lookups);
        table.featureLookups = std::move(featureLookups);
        table.feature = "kern";
        table.script = script;
        return testing::build_gpos(table);
    }

    /// <summary>
    /// A pair adjustment lookup (type 2) of these subtables.
    /// </summary>
    [[nodiscard]] testing::test_lookup pair_lookup(
      std::vector<std::vector<std::byte>> subtables,
      bool viaExtension = false
    ) {
        return testing::test_lookup{.type = 2, .subtables = std::move(subtables), .viaExtension = viaExtension};
    }

    /// <summary>
    /// The test font with this GPOS table and, when given, a 'kern' table of these pairs.
    /// </summary>
    [[nodiscard]] std::vector<std::byte> kerned_font(
      std::vector<std::byte> gpos,
      std::vector<testing::kern_pair> kernPairs = {}
    ) {
        testing::ligature_font_options options = {};
        options.gpos = std::move(gpos);
        options.kernPairs = std::move(kernPairs);
        return testing::make_ligature_font(options);
    }

    [[nodiscard]] opentype_font parsed_font(std::vector<std::byte> bytes) {
        core::result<opentype_font> parsed = opentype_font::parse(std::move(bytes));
        CONJURE_REQUIRE_OK(parsed);
        return std::move(parsed).value();
    }

    [[nodiscard]] std::vector<glyph_kerning> pairs_of(const opentype_font &font, const std::vector<u16> &glyphs) {
        core::result<std::vector<glyph_kerning>> pairs = font.kerning_pairs(glyphs);
        CONJURE_REQUIRE_OK(pairs);
        return std::move(pairs).value();
    }

    /// <summary>
    /// 'count' empty format 1 pair subtables: each kerns nothing, and each has its own offset.
    /// </summary>
    [[nodiscard]] std::vector<std::vector<std::byte>> empty_pair_subtables(usize count) {
        return std::vector<std::vector<std::byte>>(count, testing::pair_format1({}));
    }

    // Offset 10 of the two GPOS tables below: a lookup list of one lookup, a pair adjustment of 'a' before 'x' by -30.
    constexpr std::array<u16, 18> SHARED_LOOKUP = {
        1, 4,                                               // 10, lookup list: one lookup, at 14
        2, 0, 1, 8,                                         // 14, lookup: pair adjustment, one subtable, at 22
        1, 12, testing::VALUE_X_ADVANCE, 0, 1, 18,          // 22, format 1: coverage at 34, one pair set, at 40
        1, 1, GLYPH_A,                                      // 34, coverage
        1, GLYPH_X, static_cast<u16>(-30),                  // 40, pair set
    };

    /// <summary>
    /// The bytes of a GPOS table: 'head' (its first 10 bytes), SHARED_LOOKUP, 'tail' (offset 46 on) and 'zeros' more
    /// words of 0.
    /// </summary>
    [[nodiscard]] std::vector<std::byte> gpos_of_words(
      const std::vector<u16> &head,
      const std::vector<u16> &tail,
      usize zeros
    ) {
        std::vector<u16> words = head;
        words.insert(words.end(), SHARED_LOOKUP.begin(), SHARED_LOOKUP.end());
        words.insert(words.end(), tail.begin(), tail.end());
        words.resize(words.size() + zeros, 0);
        std::vector<std::byte> gpos(words.size() * 2);
        for (usize word = 0; word < words.size(); ++word) {
            write_u16(gpos, word * 2, words[word]);
        }
        return gpos;
    }

    /// <summary>
    /// A GPOS table whose latn script names 65,535 features and whose 'kern' feature lists 65,535 lookups, both lists
    /// the same zeros, so each names feature 0 and lookup 0: 131 KB that spell 4.3 billion lookup indices.
    /// </summary>
    [[nodiscard]] std::vector<std::byte> repeating_gpos() {
        return gpos_of_words(
          {1, 0, 54, 46, 10},
          {
              1, 0x6B65, 0x726E, 22,                        // 46, feature list: 'kern', at 68
              1, 0x6C61, 0x746E, 8,                         // 54, script list: latn, at 62
              4, 0,                                         // 62, script: its default language system, at 66
              0, 0, 0xFFFF,                                 // 66, feature 0 required and 65,535 more, from 72 on
          },
          65535
        );
    }

    /// <summary>
    /// A GPOS table with two 'kern' features that share one list of 'lookups' lookups.
    /// </summary>
    [[nodiscard]] std::vector<std::byte> sharing_gpos(u16 lookups) {
        return gpos_of_words(
          {1, 0, 60, 46, 10},
          {
              2, 0x6B65, 0x726E, 36, 0x6B65, 0x726E, 36,    // 46, feature list: 'kern' twice, at 82
              1, 0x6C61, 0x746E, 8,                         // 60, script list: latn, at 68
              4, 0,                                         // 68, script: its default language system, at 72
              0, 0xFFFF, 2, 0, 1,                           // 72, none required; features 0 and 1
              0, lookups,                                   // 82, the feature
          },
          lookups
        );
    }
}

TEST_SUITE("text/opentype_font") {
    TEST_CASE("opentype_font - parses the test font: glyphs, metrics, advances and the character map") {
        core::result<opentype_font> parsed = opentype_font::parse(testing::make_ligature_font());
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
        CHECK(font.advance(glyph_id(ligature_glyph::HYPHEN)) == testing::LIGATURE_FONT_CELL);
        CHECK(font.advance(glyph_id(ligature_glyph::BAD_WIDE)) == testing::LIGATURE_FONT_CELL * 2);
        CHECK(font.advance(glyph_id(ligature_glyph::COUNT)) == 0);
        CHECK_FALSE(font.table(opentype_tag("GSUB")).empty());
        CHECK(font.table(opentype_tag("kern")).empty());
        CHECK(font.data().size() == testing::make_ligature_font().size());
    }

    TEST_CASE("opentype_font - refuses what is not a single sfnt font or does not fit") {
        const std::vector<std::byte> font = testing::make_ligature_font();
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
        const core::result<face_metrics> metrics = read_face_metrics(testing::make_ligature_font());
        CONJURE_REQUIRE_OK(metrics);
        CHECK(metrics.value().line_ratio() == doctest::Approx(1.0));
        CONJURE_CHECK_ERROR(read_face_metrics(std::vector<std::byte>(4)), core::error_code::INVALID_ARGUMENT);
        std::vector<std::byte> flat = testing::make_ligature_font();
        const usize hhea = read_u32(flat, table_record(flat, "hhea") + 8);
        write_u16(flat, hhea + 4, 0);
        write_u16(flat, hhea + 6, 0);
        CONJURE_CHECK_ERROR(read_face_metrics(flat), core::error_code::INVALID_ARGUMENT);
        CHECK(face_metrics{}.line_ratio() == 0.0f);
    }

    TEST_CASE("read_face_metrics - refuses an em outside the 16 to 16384 units OpenType allows") {
        const std::vector<std::byte> font = testing::make_ligature_font();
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
            testing::ligature_font_options options = {};
            options.equalGlyphArrayDelta = 5;
            core::result<opentype_font> parsed = opentype_font::parse(testing::make_ligature_font(options));
            CONJURE_REQUIRE_OK(parsed);
            CHECK(parsed.value().glyph_for(U'=') == glyph_id(ligature_glyph::EQUAL));
            CHECK(parsed.value().glyph_for(U'-') == glyph_id(ligature_glyph::HYPHEN));
        }
        SUBCASE("zero search fields leave the search on the first segment") {
            testing::ligature_font_options options = {};
            options.zeroSearchFields = true;
            core::result<opentype_font> parsed = opentype_font::parse(testing::make_ligature_font(options));
            CONJURE_REQUIRE_OK(parsed);
            CHECK(parsed.value().glyph_for(U' ') == glyph_id(ligature_glyph::SPACE));
            CHECK(parsed.value().glyph_for(U'-') == 0);
            CHECK(parsed.value().glyph_for(U'x') == 0);
        }
        SUBCASE("a lookup that would leave the character map gives glyph 0") {
            std::vector<std::byte> font = testing::make_ligature_font();
            const usize cmap = read_u32(font, table_record(font, "cmap") + 8);
            write_u16(font, cmap + 12 + 12, 0x7FF0);    // rangeShift: the first step reads far past the map
            core::result<opentype_font> parsed = opentype_font::parse(font);
            CONJURE_REQUIRE_OK(parsed);
            CHECK(parsed.value().glyph_for(U'-') == 0);
        }
    }

    TEST_CASE("opentype_font - maps a character through format 4 as OpenType defines when its caller asks for it") {
        constexpr character_map_rule RULE = character_map_rule::OPENTYPE;
        testing::ligature_font_options options = {};
        const core::result<opentype_font> usual = opentype_font::parse(testing::make_ligature_font(options));
        CONJURE_REQUIRE_OK(usual);
        // On a map that is as it should be the rules agree, about unmapped characters too.
        const core::result<opentype_font> same = opentype_font::parse(testing::make_ligature_font(options), RULE);
        CONJURE_REQUIRE_OK(same);
        for (u32 character = 0; character <= 0x10010; ++character) {
            const char32_t at = static_cast<char32_t>(character);
            if (same.value().glyph_for(at) != usual.value().glyph_for(at)) {
                FAIL("U+", character, " maps to ", same.value().glyph_for(at));
            }
        }

        SUBCASE("a glyphIdArray entry has its segment's idDelta added, modulo 65536, unless it is 0") {
            options.equalGlyphArrayDelta = 5;
            const core::result<opentype_font> up = opentype_font::parse(testing::make_ligature_font(options), RULE);
            CONJURE_REQUIRE_OK(up);
            CHECK(up.value().glyph_for(U'=') == glyph_id(ligature_glyph::EQUAL) + 5);
            CHECK(up.value().glyph_for(U'-') == glyph_id(ligature_glyph::HYPHEN));
            options.equalGlyphArrayDelta = 0xFFFF;
            std::vector<std::byte> font = testing::make_ligature_font(options);
            const core::result<opentype_font> down = opentype_font::parse(font, RULE);
            CONJURE_REQUIRE_OK(down);
            CHECK(down.value().glyph_for(U'=') == glyph_id(ligature_glyph::EQUAL) - 1);

            // The array's one entry ends the subtable, whose length is two bytes in: 0 is no glyph, whatever idDelta.
            const usize subtable = read_u32(font, table_record(font, "cmap") + 8) + 12;
            const usize entry = subtable + read_u16(font, subtable + 2) - 2;
            REQUIRE(read_u16(font, entry) == glyph_id(ligature_glyph::EQUAL));
            write_u16(font, entry, 0);
            const core::result<opentype_font> none = opentype_font::parse(font, RULE);
            CONJURE_REQUIRE_OK(none);
            CHECK(none.value().glyph_for(U'=') == 0);
        }
        SUBCASE("the three search fields are not read") {
            std::vector<std::byte> font = testing::make_ligature_font(options);
            const usize subtable = read_u32(font, table_record(font, "cmap") + 8) + 12;
            for (const u16 value : {u16{0}, u16{0x7FF0}}) {
                CAPTURE(value);
                write_u16(font, subtable + 8, value);
                write_u16(font, subtable + 10, value);
                write_u16(font, subtable + 12, value);
                const core::result<opentype_font> parsed = opentype_font::parse(font, RULE);
                CONJURE_REQUIRE_OK(parsed);
                CHECK(parsed.value().characters() == usual.value().characters());
            }
        }
        SUBCASE("a glyphIdArray entry outside the character map gives glyph 0") {
            options.equalGlyphArrayDelta = 5;
            std::vector<std::byte> font = testing::make_ligature_font(options);
            const usize subtable = read_u32(font, table_record(font, "cmap") + 8) + 12;
            const usize segments = static_cast<usize>(read_u16(font, subtable + 6)) / 2;
            usize ranged = 0;
            for (usize segment = 0; segment < segments; ++segment) {
                const usize rangeOffset = subtable + 16 + segments * 6 + segment * 2;
                if (read_u16(font, rangeOffset) != 0) {
                    write_u16(font, rangeOffset, 0xFFF0);
                    ++ranged;
                }
            }
            REQUIRE(ranged == 1);
            const core::result<opentype_font> parsed = opentype_font::parse(font, RULE);
            CONJURE_REQUIRE_OK(parsed);
            CHECK(parsed.value().glyph_for(U'=') == 0);
            CHECK(parsed.value().glyph_for(U'-') == glyph_id(ligature_glyph::HYPHEN));
        }
    }

    TEST_CASE("opentype_font - characters() is every character glyph_for() gives a glyph, in order") {
        const auto swept = [](const opentype_font &font) {
            std::vector<std::pair<char32_t, u16>> characters = {};
            for (u32 character = 0; character <= 0x10FFFF; ++character) {
                const u16 glyph = font.glyph_for(static_cast<char32_t>(character));
                if (glyph != 0) {
                    characters.emplace_back(static_cast<char32_t>(character), glyph);
                }
            }
            return characters;
        };
        std::vector<std::byte> font = testing::make_ligature_font();
        core::result<opentype_font> segments = opentype_font::parse(font);
        CONJURE_REQUIRE_OK(segments);
        CHECK(segments.value().characters().size() == 11);
        CHECK(segments.value().characters() == swept(segments.value()));

        // The same bytes as 8 groups of format 12: characters past U+FFFF, groups that touch and overlap, one that maps
        // past the font's glyphs, and a last one that runs on past Unicode.
        const usize subtable = read_u32(font, table_record(font, "cmap") + 8) + 12;
        struct map_group {
            u32 first = 0;
            u32 last = 0;
            u32 glyph = 0;
        };
        constexpr std::array<map_group, 8> GROUPS = {{
            {0x20, 0x22, 1},
            {0x23, 0x24, 5},
            {0x61, 0x64, 7},
            {0x63, 0x66, 2},
            {0x4E00, 0x4E01, 9},
            {0xF000, 0xF003, 4000},
            {0x1F600, 0x1F602, 3},
            {0x10FFFC, 0xFFFFFFFF, 1},
        }};
        write_u16(font, subtable, 12);
        write_u32(font, subtable + 12, static_cast<u32>(GROUPS.size()));
        for (usize group = 0; group < GROUPS.size(); ++group) {
            write_u32(font, subtable + 16 + group * 12, GROUPS[group].first);
            write_u32(font, subtable + 16 + group * 12 + 4, GROUPS[group].last);
            write_u32(font, subtable + 16 + group * 12 + 8, GROUPS[group].glyph);
        }
        core::result<opentype_font> groups = opentype_font::parse(font);
        CONJURE_REQUIRE_OK(groups);
        const std::vector<std::pair<char32_t, u16>> characters = groups.value().characters();
        CHECK(characters == swept(groups.value()));
        CHECK(characters.front() == std::pair(U' ', u16{1}));
        CHECK(characters.back() == std::pair(static_cast<char32_t>(0x10FFFF), u16{4}));
        CHECK(std::ranges::find(characters, std::pair(static_cast<char32_t>(0x1F602), u16{5})) != characters.end());
    }

    TEST_CASE("opentype_font - refuses a character map or advances cut short, to the byte") {
        const std::vector<std::byte> font = testing::make_ligature_font();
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
        core::result<opentype_font> parsed = opentype_font::parse(testing::make_ligature_font());
        CONJURE_REQUIRE_OK(parsed);
        opentype_font moved = std::move(parsed).value();
        CHECK(moved.glyph_for(U'=') == glyph_id(ligature_glyph::EQUAL));
        opentype_font other = {};
        CHECK(other.glyph_count() == 0);
        CHECK(other.table(opentype_tag("cmap")).empty());
        other = std::move(moved);
        CHECK(other.advance(glyph_id(ligature_glyph::EQUAL)) == testing::LIGATURE_FONT_CELL);
    }

    TEST_CASE("opentype_font - kerns through a 'kern' table's horizontal format 0 subtable") {
        testing::ligature_font_options options = {};
        options.outlineGlyphs = true;
        options.kernPairs = testing::standard_kern_pairs(options);
        const opentype_font font = parsed_font(testing::make_ligature_font(options));
        CHECK(font.has_kerning());
        CHECK(font.kerning(GLYPH_A, GLYPH_X) == -80);
        CHECK(font.kerning(GLYPH_X, GLYPH_A) == -40);
        CHECK(font.kerning(GLYPH_ZERO, GLYPH_ZERO) == 20);
        CHECK(font.kerning(testing::outline_glyph_id(options, testing::outline_glyph::TRIANGLE), GLYPH_A) == -60);
        CHECK(font.kerning(GLYPH_A, GLYPH_A) == 0);
        CHECK(font.kerning(GLYPH_X, GLYPH_X) == 0);
        CHECK(font.kerning(0xFFFF, 0xFFFF) == 0);

        const opentype_font plain = parsed_font(testing::make_ligature_font());
        CHECK_FALSE(plain.has_kerning());
        CHECK(plain.kerning(GLYPH_A, GLYPH_X) == 0);
        CHECK(opentype_font{}.kerning(GLYPH_A, GLYPH_X) == 0);
    }

    TEST_CASE("opentype_font - a 'kern' subtable that is not horizontal format 0 pairs, or Apple's table, gives none") {
        testing::ligature_font_options options = {};
        options.kernPairs = testing::standard_kern_pairs(options);
        const std::vector<std::byte> font = testing::make_ligature_font(options);
        const usize kern = read_u32(font, table_record(font, "kern") + 8);
        for (const u32 coverage : {0x0000u, 0x0003u, 0x0005u, 0x0201u}) {
            CAPTURE(coverage);
            std::vector<std::byte> other = font;
            write_u16(other, kern + 8, coverage);
            const opentype_font parsed = parsed_font(std::move(other));
            CHECK_FALSE(parsed.has_kerning());
            CHECK(parsed.kerning(GLYPH_A, GLYPH_X) == 0);
        }
        std::vector<std::byte> apple = font;
        write_u16(apple, kern, 1);
        CHECK(parsed_font(std::move(apple)).kerning(GLYPH_A, GLYPH_X) == 0);
    }

    TEST_CASE("opentype_font - refuses 'kern' pairs that leave the table") {
        testing::ligature_font_options options = {};
        options.kernPairs = testing::standard_kern_pairs(options);
        std::vector<std::byte> font = testing::make_ligature_font(options);
        const usize kern = read_u32(font, table_record(font, "kern") + 8);
        write_u16(font, kern + 10, 4);  // one pair more than the table holds
        CHECK(refusal(font).find("'kern'") != std::string::npos);

        // Who draws without kerning takes the font all the same.
        const core::result<opentype_font> skipped =
          opentype_font::parse(font, character_map_rule::STB_TRUETYPE, kerning_tables::SKIP);
        CONJURE_REQUIRE_OK(skipped);
        CHECK_FALSE(skipped.value().has_kerning());
        CHECK(skipped.value().kerning(GLYPH_A, GLYPH_X) == 0);
        CHECK(skipped.value().glyph_for(U'-') == glyph_id(ligature_glyph::HYPHEN));
    }

    TEST_CASE("opentype_font - kerns through GPOS pair adjustment format 1, reading the first record's XAdvance") {
        const std::vector<testing::kern_pair> pairs = {{GLYPH_A, GLYPH_X, -80}, {GLYPH_X, GLYPH_A, -40},
          {GLYPH_A, GLYPH_ZERO, 15}};
        for (const u16 valueFormat1 : {testing::VALUE_X_ADVANCE,
               static_cast<u16>(testing::VALUE_X_PLACEMENT | testing::VALUE_Y_PLACEMENT | testing::VALUE_X_ADVANCE |
                 testing::VALUE_Y_ADVANCE | 0x00F0u)}) {
            CAPTURE(valueFormat1);
            const opentype_font font = parsed_font(
              kerned_font(kern_gpos({pair_lookup({testing::pair_format1(pairs, valueFormat1, 0x0005)})}, {0}))
            );
            CHECK(font.has_kerning());
            CHECK(font.kerning(GLYPH_A, GLYPH_X) == -80);
            CHECK(font.kerning(GLYPH_X, GLYPH_A) == -40);
            CHECK(font.kerning(GLYPH_A, GLYPH_ZERO) == 15);
            CHECK(font.kerning(GLYPH_A, GLYPH_A) == 0);
            CHECK(font.kerning(GLYPH_ZERO, GLYPH_A) == 0);
        }
        // A first record without an XAdvance kerns nothing.
        const opentype_font placementOnly = parsed_font(
          kerned_font(kern_gpos({pair_lookup({testing::pair_format1(pairs, testing::VALUE_X_PLACEMENT)})}, {0}))
        );
        CHECK(placementOnly.kerning(GLYPH_A, GLYPH_X) == 0);
    }

    TEST_CASE("opentype_font - kerns through GPOS pair adjustment format 2 classes") {
        testing::test_pair_classes classes = {};
        classes.coverage = {GLYPH_A, GLYPH_ZERO, GLYPH_X};
        // First classes: 'a' 1, '0' 0 (listed), 'x' 2; second classes: 'x' 1, '.' 2, every other glyph 0.
        classes.first = testing::test_class_definition{.format = 1, .first = GLYPH_A, .classes = {1, 0, 2}};
        classes.second.format = 2;
        classes.second.ranges = {{GLYPH_X, GLYPH_X, 1}, {GLYPH_PERIOD, GLYPH_PERIOD, 2}};
        classes.class1Count = 3;
        classes.class2Count = 3;
        classes.xAdvances = {5, 6, 7, -10, -80, -30, 11, 12, 13};
        classes.valueFormat2 = testing::VALUE_X_ADVANCE;
        const opentype_font font =
          parsed_font(kerned_font(kern_gpos({pair_lookup({testing::pair_format2(classes)})}, {0})));
        CHECK(font.kerning(GLYPH_A, GLYPH_X) == -80);
        CHECK(font.kerning(GLYPH_A, GLYPH_PERIOD) == -30);
        CHECK(font.kerning(GLYPH_A, GLYPH_A) == -10);       // second class 0
        CHECK(font.kerning(GLYPH_ZERO, GLYPH_X) == 6);      // first class 0
        CHECK(font.kerning(GLYPH_X, GLYPH_PERIOD) == 13);
        CHECK(font.kerning(GLYPH_PERIOD, GLYPH_X) == 0);    // not covered
    }

    TEST_CASE("opentype_font - kerns through extension lookups (GPOS type 9)") {
        const opentype_font font = parsed_font(kerned_font(kern_gpos(
          {pair_lookup({testing::pair_format1({{GLYPH_A, GLYPH_X, -70}})}, true)},
          {0}
        )));
        CHECK(font.has_kerning());
        CHECK(font.kerning(GLYPH_A, GLYPH_X) == -70);
        CHECK(font.kerning(GLYPH_X, GLYPH_A) == 0);
    }

    TEST_CASE("opentype_font - GPOS lookups: the first subtable that applies, lookups adding, each listed once") {
        testing::test_pair_classes coveringZero = {};
        coveringZero.coverage = {GLYPH_ZERO};
        coveringZero.xAdvances = {0};
        const std::vector<testing::test_lookup> lookups = {
            // Lookup 0: a format 1 miss falls through to the next subtable; a format 2 hit stops the lookup.
            pair_lookup({testing::pair_format1({{GLYPH_A, GLYPH_X, -10}}),
              testing::pair_format1({{GLYPH_A, GLYPH_X, -99}, {GLYPH_A, GLYPH_ZERO, -5}}),
              testing::pair_format2(coveringZero),
              testing::pair_format1({{GLYPH_ZERO, GLYPH_X, -99}})}),
            // Lookup 1: another adjustment of "ax", and a lookup type kerning does not read.
            pair_lookup({testing::pair_format1({{GLYPH_A, GLYPH_X, -4}})}),
            testing::test_lookup{.type = 1, .subtables = {testing::single_format1({GLYPH_A}, 1)}},
            // Lookup 3: outside the feature.
            pair_lookup({testing::pair_format1({{GLYPH_X, GLYPH_A, -99}})}),
        };
        const opentype_font font = parsed_font(kerned_font(kern_gpos(lookups, {1, 0, 2, 1})));
        CHECK(font.kerning(GLYPH_A, GLYPH_X) == -14);
        CHECK(font.kerning(GLYPH_A, GLYPH_ZERO) == -5);
        CHECK(font.kerning(GLYPH_ZERO, GLYPH_X) == 0);
        CHECK(font.kerning(GLYPH_X, GLYPH_A) == 0);
    }

    TEST_CASE("opentype_font - adjustments that add past the i16 range saturate") {
        const opentype_font font = parsed_font(kerned_font(kern_gpos(
          {pair_lookup({testing::pair_format1({{GLYPH_A, GLYPH_X, -30000}})}),
            pair_lookup({testing::pair_format1({{GLYPH_A, GLYPH_X, -30000}, {GLYPH_X, GLYPH_A, 30000}})}),
            pair_lookup({testing::pair_format1({{GLYPH_X, GLYPH_A, 30000}})})},
          {0, 1, 2}
        )));
        CHECK(font.kerning(GLYPH_A, GLYPH_X) == -32768);
        CHECK(font.kerning(GLYPH_X, GLYPH_A) == 32767);
    }

    TEST_CASE("opentype_font - a GPOS 'kern' feature replaces the 'kern' table, and without one the table kerns") {
        const std::vector<testing::kern_pair> legacy = {{GLYPH_A, GLYPH_X, -80}, {GLYPH_X, GLYPH_A, -40}};
        const std::vector<std::byte> pairs = testing::pair_format1({{GLYPH_A, GLYPH_X, -10}});

        const opentype_font both = parsed_font(kerned_font(kern_gpos({pair_lookup({pairs})}, {0}), legacy));
        CHECK(both.kerning(GLYPH_A, GLYPH_X) == -10);
        CHECK(both.kerning(GLYPH_X, GLYPH_A) == 0);

        // latn is read when there is no DFLT; another script, another feature or no lookups leave the 'kern' table.
        const opentype_font latin = parsed_font(kerned_font(kern_gpos({pair_lookup({pairs})}, {0}, "latn"), legacy));
        CHECK(latin.kerning(GLYPH_A, GLYPH_X) == -10);
        const opentype_font cyrillic = parsed_font(kerned_font(kern_gpos({pair_lookup({pairs})}, {0}, "cyrl"), legacy));
        CHECK(cyrillic.kerning(GLYPH_A, GLYPH_X) == -80);
        testing::test_gsub mark = {};
        mark.lookups = {pair_lookup({pairs})};
        mark.featureLookups = {0};
        mark.feature = "mark";
        const opentype_font otherFeature = parsed_font(kerned_font(testing::build_gpos(mark), legacy));
        CHECK(otherFeature.kerning(GLYPH_A, GLYPH_X) == -80);
        const opentype_font noLookups = parsed_font(kerned_font(kern_gpos({pair_lookup({pairs})}, {}), legacy));
        CHECK(noLookups.kerning(GLYPH_A, GLYPH_X) == -80);
        mark.feature = "kern";
        mark.majorVersion = 2;
        const opentype_font newer = parsed_font(kerned_font(testing::build_gpos(mark), legacy));
        CHECK(newer.kerning(GLYPH_A, GLYPH_X) == -80);

        // A 'kern' feature of lookups kerning does not read still replaces the table.
        const opentype_font unread = parsed_font(kerned_font(
          kern_gpos({testing::test_lookup{.type = 1, .subtables = {testing::single_format1({GLYPH_A}, 1)}}}, {0}),
          legacy
        ));
        CHECK(unread.has_kerning());
        CHECK(unread.kerning(GLYPH_A, GLYPH_X) == 0);
    }

    TEST_CASE("opentype_font - GPOS kerning reads latn before DFLT, and the next script when one lists no 'kern'") {
        const std::vector<testing::kern_pair> legacy = {{GLYPH_A, GLYPH_X, -80}};
        // Lookup 0 kerns "ax" by -10, lookup 1 by -20.
        const std::vector<testing::test_lookup> lookups = {
            pair_lookup({testing::pair_format1({{GLYPH_A, GLYPH_X, -10}})}),
            pair_lookup({testing::pair_format1({{GLYPH_A, GLYPH_X, -20}})}),
        };
        const auto twoScripts = [&lookups](std::string_view firstFeature, std::string_view secondFeature) {
            testing::test_gsub table = {};
            table.lookups = lookups;
            table.script = "DFLT";
            table.feature = firstFeature;
            table.featureLookups = {0};
            table.secondScript = "latn";
            table.secondFeature = secondFeature;
            table.secondFeatureLookups = {1};
            return table;
        };

        // DFLT and latn list different 'kern' lookups: latn's apply, whichever the script list names first.
        CHECK(parsed_font(kerned_font(testing::build_gpos(twoScripts("kern", "kern")), legacy))
                .kerning(GLYPH_A, GLYPH_X) == -20);
        testing::test_gsub latinFirst = twoScripts("kern", "kern");
        latinFirst.script = "latn";
        latinFirst.secondScript = "DFLT";
        CHECK(parsed_font(kerned_font(testing::build_gpos(latinFirst), legacy)).kerning(GLYPH_A, GLYPH_X) == -10);

        // Only latn lists 'kern': its lookups kern, not the legacy table.
        CHECK(parsed_font(kerned_font(testing::build_gpos(twoScripts("mark", "kern")), legacy))
                .kerning(GLYPH_A, GLYPH_X) == -20);

        // latn lists no 'kern' (or has no default language system): DFLT's lookups kern.
        CHECK(parsed_font(kerned_font(testing::build_gpos(twoScripts("kern", "mark")), legacy))
                .kerning(GLYPH_A, GLYPH_X) == -10);
        testing::test_gsub noLookups = twoScripts("kern", "kern");
        noLookups.secondFeatureLookups = {};
        CHECK(parsed_font(kerned_font(testing::build_gpos(noLookups), legacy)).kerning(GLYPH_A, GLYPH_X) == -10);
        std::vector<std::byte> noLanguage = kerned_font(testing::build_gpos(twoScripts("kern", "kern")), legacy);
        const usize gpos = read_u32(noLanguage, table_record(noLanguage, "GPOS") + 8);
        const usize scriptList = gpos + read_u16(noLanguage, gpos + 4);
        REQUIRE(read_u32(noLanguage, scriptList + 8) == opentype_tag("latn"));
        write_u16(noLanguage, scriptList + read_u16(noLanguage, scriptList + 12), 0);
        CHECK(parsed_font(noLanguage).kerning(GLYPH_A, GLYPH_X) == -10);

        // Neither lists 'kern': the legacy table kerns.
        CHECK(parsed_font(kerned_font(testing::build_gpos(twoScripts("mark", "mark")), legacy))
                .kerning(GLYPH_A, GLYPH_X) == -80);
    }

    TEST_CASE("opentype_font - a format 2 class past its class count does not apply, so the next subtable may") {
        testing::test_pair_classes classes = {};
        classes.coverage = {GLYPH_A, GLYPH_X};
        // 'a' is first class 0 and 'x' first class 5, past class1Count 1; 'x' is second class 4, past class2Count 2.
        classes.first = testing::test_class_definition{.format = 2, .ranges = {{GLYPH_X, GLYPH_X, 5}}};
        classes.second = testing::test_class_definition{.format = 2, .ranges = {{GLYPH_X, GLYPH_X, 4}}};
        classes.class1Count = 1;
        classes.class2Count = 2;
        classes.xAdvances = {-7, -9};
        const opentype_font font = parsed_font(kerned_font(kern_gpos(
          {pair_lookup({testing::pair_format2(classes), testing::pair_format1({{GLYPH_A, GLYPH_X, -20}})})},
          {0}
        )));
        CHECK(font.kerning(GLYPH_A, GLYPH_X) == -20);       // second class past the count: the format 1 pair
        CHECK(font.kerning(GLYPH_X, GLYPH_A) == 0);         // first class past the count, and no other pair
        CHECK(font.kerning(GLYPH_A, GLYPH_A) == -7);        // classes 0 and 0
    }

    TEST_CASE("opentype_font - kerning_pairs gives kerning() of every pair it kerns, in list order") {
        // Lookup 0 holds a format 1 subtable, then a format 2 one that the pairs it misses fall through to.
        testing::test_pair_classes classes = {};
        classes.coverage = {GLYPH_A, GLYPH_ZERO, GLYPH_X, GLYPH_PERIOD};
        classes.first.format = 2;
        classes.first.ranges = {{GLYPH_A, GLYPH_A, 1}, {GLYPH_X, GLYPH_X, 2}};
        // '.' is second class 3, past class2Count, so no pair ending in it applies.
        classes.second = testing::test_class_definition{.format = 1, .first = GLYPH_A, .classes = {1, 0, 2, 3}};
        classes.class1Count = 3;
        classes.class2Count = 3;
        classes.xAdvances = {0, 4, -3, -20, 8, -60, 6, -9, 0};
        const std::vector<testing::test_lookup> lookups = {
            pair_lookup({testing::pair_format1({{GLYPH_A, GLYPH_X, -50}, {GLYPH_A, GLYPH_ZERO, 12},
                           {GLYPH_X, GLYPH_PERIOD, -7}}),
              testing::pair_format2(classes)}),
            pair_lookup({testing::pair_format1({{GLYPH_A, GLYPH_X, -10}, {GLYPH_PERIOD, GLYPH_A, 30000}})}, true),
            // Its first subtable applies to "xx" with 0, so the second never does.
            pair_lookup({testing::pair_format1({{GLYPH_PERIOD, GLYPH_A, 30000}, {GLYPH_X, GLYPH_X, 0}}),
              testing::pair_format1({{GLYPH_X, GLYPH_X, -99}})}),
        };
        const opentype_font font = parsed_font(kerned_font(kern_gpos(lookups, {2, 0, 1})));
        CHECK(font.kerning(GLYPH_A, GLYPH_X) == -60);
        CHECK(font.kerning(GLYPH_A, GLYPH_A) == 8);
        CHECK(font.kerning(GLYPH_A, GLYPH_ZERO) == 12);
        CHECK(font.kerning(GLYPH_ZERO, GLYPH_X) == -3);
        CHECK(font.kerning(GLYPH_X, GLYPH_PERIOD) == -7);
        CHECK(font.kerning(GLYPH_PERIOD, GLYPH_A) == 32767);
        CHECK(font.kerning(GLYPH_X, GLYPH_X) == 0);
        CHECK(font.kerning(GLYPH_A, GLYPH_PERIOD) == 0);

        // Every glyph of the font, one twice and one it does not have, in no sorted order.
        std::vector<u16> glyphs = {GLYPH_A, 200};
        for (u16 glyph = glyph_id(ligature_glyph::COUNT); glyph > 0; --glyph) {
            glyphs.push_back(static_cast<u16>(glyph - 1));
        }
        std::vector<glyph_kerning> expected = {};
        for (const u16 left : glyphs) {
            for (const u16 right : glyphs) {
                const i16 value = font.kerning(left, right);
                if (value != 0) {
                    expected.push_back({left, right, value});
                }
            }
        }
        CHECK(expected.size() > 8);
        CHECK(pairs_of(font, glyphs) == expected);
        CHECK(pairs_of(font, {}).empty());
    }

    TEST_CASE("opentype_font - kerning_pairs reads a 'kern' table pair by pair") {
        const std::vector<testing::kern_pair> legacy = {{GLYPH_A, GLYPH_X, -80}, {GLYPH_X, GLYPH_A, -40}};
        const opentype_font font = parsed_font(kerned_font({}, legacy));
        const std::vector<u16> glyphs = {GLYPH_X, GLYPH_ZERO, GLYPH_A};
        const std::vector<glyph_kerning> expected = {{GLYPH_X, GLYPH_A, -40}, {GLYPH_A, GLYPH_X, -80}};
        CHECK(pairs_of(font, glyphs) == expected);
        CHECK(pairs_of(parsed_font(kerned_font({})), glyphs).empty());
    }

    TEST_CASE("opentype_font - kerning_pairs applies a subtable two lookups share in each, as kerning() does") {
        testing::test_pair_classes classes = {};
        classes.coverage = {GLYPH_A, GLYPH_X};
        classes.first.format = 2;
        classes.first.ranges = {{GLYPH_X, GLYPH_X, 1}};
        classes.second = testing::test_class_definition{.format = 1, .first = GLYPH_A, .classes = {0, 0, 1}};
        classes.class1Count = 2;
        classes.class2Count = 2;
        classes.xAdvances = {-5, 7, 11, -13};
        // Applies to every pair whose left glyph is 'x', so lookup 1's second subtable never does; its second classes
        // are not that subtable's.
        testing::test_pair_classes leftX = {};
        leftX.coverage = {GLYPH_X};
        leftX.first = testing::test_class_definition{.format = 1, .first = GLYPH_X, .classes = {0}};
        leftX.second = testing::test_class_definition{.format = 1, .first = GLYPH_A, .classes = {1, 0, 0, 1}};
        leftX.class2Count = 2;
        leftX.xAdvances = {0, 40};
        const std::vector<testing::test_lookup> lookups = {
            pair_lookup({testing::pair_format1({{GLYPH_A, GLYPH_X, 100}})}),
            pair_lookup({testing::pair_format2(leftX), testing::pair_format2(classes)}),
        };
        // Lookup 0's one subtable offset is pointed at lookup 1's second subtable, so both lookups use it.
        std::vector<std::byte> bytes = kerned_font(kern_gpos(lookups, {0, 1}));
        const usize gpos = read_u32(bytes, table_record(bytes, "GPOS") + 8);
        const usize lookupList = gpos + read_u16(bytes, gpos + 8);
        const usize firstLookup = lookupList + read_u16(bytes, lookupList + 2);
        const usize secondLookup = lookupList + read_u16(bytes, lookupList + 4);
        const usize shared = secondLookup + read_u16(bytes, secondLookup + 8);
        REQUIRE(shared > firstLookup);
        REQUIRE(shared - firstLookup <= 0xFFFFu);
        write_u16(bytes, firstLookup + 6, static_cast<u32>(shared - firstLookup));
        const opentype_font font = parsed_font(std::move(bytes));
        CHECK(font.kerning(GLYPH_A, GLYPH_X) == 14);
        CHECK(font.kerning(GLYPH_X, GLYPH_A) == 51);
        CHECK(font.kerning(GLYPH_X, GLYPH_X) == -13);
        CHECK(font.kerning(GLYPH_A, GLYPH_ZERO) == -10);
        CHECK(font.kerning(GLYPH_ZERO, GLYPH_A) == 0);

        const std::vector<u16> glyphs = {GLYPH_PERIOD, GLYPH_X, GLYPH_ZERO, GLYPH_A};
        std::vector<glyph_kerning> expected = {};
        for (const u16 left : glyphs) {
            for (const u16 right : glyphs) {
                const i16 value = font.kerning(left, right);
                if (value != 0) {
                    expected.push_back({left, right, value});
                }
            }
        }
        CHECK(expected.size() == 8);
        CHECK(pairs_of(font, glyphs) == expected);
    }

    TEST_CASE("opentype_font - a GPOS table that repeats its feature and its lookup 65,535 times is read once") {
        // Noting each repeat would take 8.6 GB. The feature is the language system's required one as well.
        const opentype_font font = parsed_font(kerned_font(repeating_gpos()));
        CHECK(font.has_kerning());
        CHECK(font.kerning(GLYPH_A, GLYPH_X) == -30);
        CHECK(pairs_of(font, {GLYPH_A, GLYPH_X}) == std::vector<glyph_kerning>{{GLYPH_A, GLYPH_X, -30}});
    }

    TEST_CASE("opentype_font - refuses 'kern' features that list more lookups together than a lookup list holds") {
        const opentype_font most = parsed_font(kerned_font(sharing_gpos(32767)));
        CHECK(most.kerning(GLYPH_A, GLYPH_X) == -30);
        CHECK(refusal(kerned_font(sharing_gpos(32768))).find("list more than 65535 lookups") != std::string::npos);
    }

    TEST_CASE("opentype_font - the 'kern' feature reaches 4096 subtables at most, those it skips included") {
        // Two lookups, since one lookup's 16-bit offsets do not reach over this many subtables.
        const auto listing = [](usize second) {
            return kerned_font(kern_gpos(
              {pair_lookup(empty_pair_subtables(2048)), pair_lookup(empty_pair_subtables(second))},
              {0, 1}
            ));
        };
        CHECK(parsed_font(listing(2048)).has_kerning());
        CHECK(refusal(listing(2049)).find("more than 4096 subtables") != std::string::npos);

        // Subtables of a format the specification does not define.
        const auto unknown = [](usize count) {
            const std::vector<std::byte> subtable = {std::byte{0}, std::byte{9}};
            return kerned_font(kern_gpos({pair_lookup(std::vector<std::vector<std::byte>>(count, subtable))}, {0}));
        };
        CHECK(parsed_font(unknown(4096)).has_kerning());
        CHECK(refusal(unknown(4097)).find("more than 4096 subtables") != std::string::npos);
    }

    TEST_CASE("opentype_font - kerning_pairs reads a subtable its lookup repeats once, and refuses too much work") {
        std::vector<u16> glyphs = {};
        for (u16 glyph = 0; glyph < 1024; ++glyph) {
            glyphs.push_back(glyph);
        }
        REQUIRE(u64{256} * 1024 * 1024 == MAX_KERNING_READS);
        const opentype_font most =
          parsed_font(kerned_font(kern_gpos({pair_lookup(empty_pair_subtables(256))}, {0})));
        CHECK(pairs_of(most, glyphs).empty());
        const opentype_font tooMany =
          parsed_font(kerned_font(kern_gpos({pair_lookup(empty_pair_subtables(257))}, {0})));
        const core::result<std::vector<glyph_kerning>> refused = tooMany.kerning_pairs(glyphs);
        CONJURE_CHECK_ERROR(refused, core::error_code::OUT_OF_RANGE);
        CHECK(refused.get_error().message().find("257 subtables") != std::string_view::npos);
        glyphs.pop_back();
        glyphs.pop_back();
        CHECK(pairs_of(tooMany, glyphs).empty());

        // 2048 offsets that all name one subtable, which kerns 'a' before 'x'.
        std::vector<std::byte> gpos = kern_gpos(
          {pair_lookup(std::vector<std::vector<std::byte>>(2048, testing::pair_format1({{GLYPH_A, GLYPH_X, -30}})))},
          {0}
        );
        const usize lookupList = read_u16(gpos, 8);
        const usize lookup = lookupList + read_u16(gpos, lookupList + 2);
        REQUIRE(read_u16(gpos, lookup + 4) == 2048);
        for (usize entry = 1; entry < 2048; ++entry) {
            write_u16(gpos, lookup + 6 + entry * 2, read_u16(gpos, lookup + 6));
        }
        const opentype_font repeated = parsed_font(kerned_font(std::move(gpos)));
        CHECK(pairs_of(repeated, glyphs) == std::vector<glyph_kerning>{{GLYPH_A, GLYPH_X, -30}});
        CHECK(repeated.kerning(GLYPH_A, GLYPH_X) == -30);
    }

    TEST_CASE("opentype_font - skips pair adjustment formats the specification does not define") {
        std::vector<std::byte> unknown = testing::pair_format1({{GLYPH_A, GLYPH_X, -10}});
        write_u16(unknown, 0, 3);
        const opentype_font font = parsed_font(kerned_font(kern_gpos(
          {pair_lookup({unknown, testing::pair_format1({{GLYPH_A, GLYPH_X, -20}})})},
          {0}
        )));
        CHECK(font.kerning(GLYPH_A, GLYPH_X) == -20);
    }

    TEST_CASE("opentype_font - refuses GPOS kerning structures that leave the table") {
        const std::vector<testing::kern_pair> pairs = {{GLYPH_A, GLYPH_X, -80}};
        const auto refused = [](std::vector<std::byte> subtable, bool viaExtension = false) {
            CHECK(refusal(kerned_font(kern_gpos({pair_lookup({std::move(subtable)}, viaExtension)}, {0})))
                    .find("'GPOS'") != std::string::npos);
        };

        std::vector<std::byte> pairSet = testing::pair_format1(pairs);
        write_u16(pairSet, read_u16(pairSet, 10), 60);          // pairValueCount past the table
        refused(pairSet);

        std::vector<std::byte> pairSetCount = testing::pair_format1(pairs);
        write_u16(pairSetCount, 8, 4000);
        refused(pairSetCount);

        std::vector<std::byte> coverage = testing::pair_format1(pairs);
        write_u16(coverage, 2, 0xFFF0);
        refused(coverage);
        std::vector<std::byte> coverageFormat = testing::pair_format1(pairs);
        write_u16(coverageFormat, read_u16(coverageFormat, 2), 3);
        refused(coverageFormat);

        testing::test_pair_classes classes = {};
        classes.coverage = {GLYPH_A};
        classes.first = testing::test_class_definition{.format = 1, .first = GLYPH_A, .classes = {0}};
        classes.second = testing::test_class_definition{.format = 2, .ranges = {{GLYPH_X, GLYPH_X, 1}}};
        classes.class2Count = 2;
        classes.xAdvances = {0, -80};
        CHECK(parsed_font(kerned_font(kern_gpos({pair_lookup({testing::pair_format2(classes)})}, {0})))
                .kerning(GLYPH_A, GLYPH_X) == -80);
        std::vector<std::byte> records = testing::pair_format2(classes);
        write_u16(records, 12, 300);                            // class1Count: records past the table
        refused(records);
        std::vector<std::byte> definition = testing::pair_format2(classes);
        write_u16(definition, static_cast<usize>(read_u16(definition, 10)) + 2, 500);     // the second's range count
        refused(definition);
        std::vector<std::byte> definitionFormat = testing::pair_format2(classes);
        write_u16(definitionFormat, read_u16(definitionFormat, 8), 7);
        refused(definitionFormat);

        // An extension subtable of an unknown format, or one cut short by the table.
        const std::vector<std::byte> extended =
          kerned_font(kern_gpos({pair_lookup({testing::pair_format1(pairs)}, true)}, {0}));
        const usize gpos = read_u32(extended, table_record(extended, "GPOS") + 8);
        const usize lookupList = gpos + read_u16(extended, gpos + 8);
        const usize lookup = lookupList + read_u16(extended, lookupList + 2);
        const usize extension = lookup + read_u16(extended, lookup + 6);
        std::vector<std::byte> extensionFormat = extended;
        write_u16(extensionFormat, extension, 2);
        CHECK(refusal(extensionFormat).find("'GPOS'") != std::string::npos);
        std::vector<std::byte> extensionOffset = extended;
        write_u32(extensionOffset, extension + 4, 0x00FFFFF0u);
        CHECK(refusal(extensionOffset).find("'GPOS'") != std::string::npos);

        // A header, feature or lookup cut short.
        std::vector<std::byte> header = extended;
        write_u32(header, table_record(header, "GPOS") + 12, 8);
        CHECK(refusal(header).find("'GPOS'") != std::string::npos);
        std::vector<std::byte> lookupCount = extended;
        write_u16(lookupCount, lookupList, 3000);
        CHECK(refusal(lookupCount).find("'GPOS'") != std::string::npos);
        std::vector<std::byte> subtableCount = extended;
        write_u16(subtableCount, lookup + 4, 3000);
        CHECK(refusal(subtableCount).find("'GPOS'") != std::string::npos);
    }

    TEST_CASE("opentype_font - the engine font's regular face kerns its known pairs") {
        core::vfs::native_file_system content(CONJURE_TEST_ENGINE_CONTENT_DIRECTORY, true);
        core::result<std::vector<std::byte>> bytes = content.read_file("fonts/inter/Inter-Regular.ttf");
        REQUIRE(bytes.has_value());
        core::result<opentype_font> parsed = opentype_font::parse(std::move(bytes).value());
        REQUIRE(parsed.has_value());
        const opentype_font &inter = parsed.value();
        CHECK(inter.has_kerning());
        CHECK(inter.metrics().unitsPerEm == 2048);
        CHECK(inter.kerning(inter.glyph_for(U'A'), inter.glyph_for(U'V')) == -140);
        CHECK(inter.kerning(inter.glyph_for(U'T'), inter.glyph_for(U'o')) == -160);
        CHECK(inter.kerning(inter.glyph_for(U'H'), inter.glyph_for(U'H')) == 0);
    }

    TEST_CASE("opentype_font - kerning_pairs fills the engine font's kerning as kerning() reads it pair by pair") {
        core::vfs::native_file_system content(CONJURE_TEST_ENGINE_CONTENT_DIRECTORY, true);
        core::result<std::vector<std::byte>> bytes = content.read_file("fonts/inter/Inter-Regular.ttf");
        REQUIRE(bytes.has_value());
        core::result<opentype_font> parsed = opentype_font::parse(std::move(bytes).value());
        REQUIRE(parsed.has_value());
        const opentype_font &inter = parsed.value();

        // The glyphs of the engine font's sets (Latin-1 and general punctuation), as the font importer kerns them.
        std::vector<u16> glyphs = {};
        for (const auto [first, last] : {std::pair{U'\x20', U'\xFF'}, std::pair{U'\x2000', U'\x206F'}}) {
            for (char32_t character = first; character <= last; ++character) {
                const u16 glyph = inter.glyph_for(character);
                if (glyph != 0) {
                    glyphs.push_back(glyph);
                }
            }
        }
        std::sort(glyphs.begin(), glyphs.end());
        glyphs.erase(std::unique(glyphs.begin(), glyphs.end()), glyphs.end());

        std::vector<glyph_kerning> expected = {};
        for (const u16 left : glyphs) {
            for (const u16 right : glyphs) {
                const i16 value = inter.kerning(left, right);
                if (value != 0) {
                    expected.push_back({left, right, value});
                }
            }
        }
        CHECK(expected.size() > 1000);
        CHECK(pairs_of(inter, glyphs) == expected);
    }
}
