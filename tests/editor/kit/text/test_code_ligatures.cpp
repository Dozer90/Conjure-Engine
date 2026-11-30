#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"

#include "kit/text/bundled_font_support.h"
#include "kit/text/ligature_test_font.h"

#include "editor/kit/text/byte_reader.h"
#include "editor/kit/text/code_ligatures.h"
#include "editor/kit/text/opentype_font.h"

#include "conjure/core/string_utils.h"

#include <array>
#include <string>
#include <string_view>
#include <vector>

// code_ligatures.h (private): the font-level decision whether calt replays (closure, advance check, private
// codepoints) and the shaping of a text into cells, over the hand-built test font and the bundled Fira Code 6.2
// (docs/design/04b_editor_widget_kit.md 3.16.2, 3.16.10).

using namespace conjure;
using namespace conjure::editor::kit::text;
using editor_test::glyph_id;
using editor_test::ligature_glyph;

namespace {
    [[nodiscard]] code_ligatures build_from(const std::vector<std::byte> &bytes) {
        core::result<opentype_font> font = opentype_font::parse(bytes);
        CONJURE_REQUIRE_OK(font);
        return code_ligatures::build(std::move(font).value());
    }

    [[nodiscard]] code_ligatures test_font_ligatures(const editor_test::ligature_font_options &options = {}) {
        return build_from(editor_test::make_ligature_font(options));
    }

    /// <summary>
    /// The codepoints of UTF-8 text.
    /// </summary>
    [[nodiscard]] std::u32string codepoints(std::string_view text) {
        return core::str::to_utf32(text);
    }

    /// <summary>
    /// The glyph a cell draws: the private codepoint's alternate, or the character's glyph.
    /// </summary>
    [[nodiscard]] u16 glyph_of_cell(const code_ligatures &ligatures, char32_t codepoint) {
        for (const alternate_glyph &alternate : ligatures.alternates()) {
            if (alternate.codepoint == codepoint) {
                return alternate.glyph;
            }
        }
        return ligatures.font().glyph_for(codepoint);
    }

    /// <summary>
    /// The samples phase 0 checked on the pinned file; each changes glyphs and keeps every advance.
    /// </summary>
    constexpr std::array<std::string_view, 10> FIRA_SAMPLES = {
        "==", "===", "!=", "!==", "->", "<=>", "=>", "--", "-->", "0xFF",
    };
}

TEST_SUITE("editor/kit/text/code_ligatures") {
    TEST_CASE("code_ligatures - the test font's calt replays with its closure under private codepoints") {
        const code_ligatures ligatures = test_font_ligatures();
        CHECK(ligatures.state() == ligature_state::ACTIVE);
        CHECK(ligatures.active());
        CHECK(ligatures.problem().empty());
        CHECK(ligatures.skipped().empty());

        // The spacer and the three ligature glyphs, in glyph order, from U+E000.
        const std::vector<alternate_glyph> expected = {
            {glyph_id(ligature_glyph::LIG), 0xE000},
            {glyph_id(ligature_glyph::HYPHEN_GREATER_LIGA), 0xE001},
            {glyph_id(ligature_glyph::EQUAL_EQUAL_LIGA), 0xE002},
            {glyph_id(ligature_glyph::EXCLAM_EQUAL_LIGA), 0xE003},
        };
        const std::vector<alternate_glyph> alternates(ligatures.alternates().begin(), ligatures.alternates().end());
        CHECK(alternates == expected);
        CHECK(ligatures.glyph_of(U'-') == glyph_id(ligature_glyph::HYPHEN));
        CHECK(ligatures.glyph_of(U'b') == NO_GLYPH);
        CHECK(ligatures.glyph_of(U'€') == NO_GLYPH);
        CHECK(ligatures.glyph_of(U'́') == NO_GLYPH);
    }

    TEST_CASE("code_ligatures - shape writes one codepoint per character and keeps unchanged bytes") {
        const code_ligatures ligatures = test_font_ligatures();
        shape_scratch scratch = {};
        std::string cells = {};
        SUBCASE("a ligature among plain characters") {
            REQUIRE(ligatures.shape("a -> x", cells, scratch));
            CHECK(codepoints(cells) == std::u32string{U'a', U' ', 0xE000, 0xE001, U' ', U'x'});
        }
        SUBCASE("== and !=") {
            REQUIRE(ligatures.shape("==", cells, scratch));
            CHECK(codepoints(cells) == std::u32string{0xE000, 0xE002});
            REQUIRE(ligatures.shape("!=", cells, scratch));
            CHECK(codepoints(cells) == std::u32string{0xE000, 0xE003});
        }
        SUBCASE("characters outside the baked ranges keep their bytes and break contexts") {
            REQUIRE(ligatures.shape("\xE2\x82\xAC->", cells, scratch));
            CHECK(codepoints(cells) == std::u32string{0x20AC, 0xE000, 0xE001});
            cells.clear();
            CHECK_FALSE(ligatures.shape("-\xE2\x82\xAC>", cells, scratch));
            CHECK(cells.empty());
        }
        SUBCASE("a text the rules leave alone, an empty text and invalid UTF-8 draw as they are") {
            CHECK_FALSE(ligatures.shape("a0x", cells, scratch));
            CHECK_FALSE(ligatures.shape("-->", cells, scratch));
            CHECK_FALSE(ligatures.shape("", cells, scratch));
            CHECK_FALSE(ligatures.shape("-\xFF>", cells, scratch));
            CHECK(cells.empty());
        }
    }

    TEST_CASE("code_ligatures - steady shaping allocates nothing once the buffers have grown") {
        const code_ligatures ligatures = test_font_ligatures();
        shape_scratch scratch = {};
        std::string cells = {};
        REQUIRE(ligatures.shape("x == a -> 0 != x", cells, scratch));
        bool shaped = false;
        CONJURE_CHECK_NO_ALLOCATIONS(shaped = ligatures.shape("x == a -> 0 != x", cells, scratch));
        CHECK(shaped);
    }

    TEST_CASE("code_ligatures - the advance check turns ligatures off for a font whose alternate is wider") {
        editor_test::ligature_font_options options = {};
        options.calt.wideAlternate = true;
        const code_ligatures ligatures = test_font_ligatures(options);
        CHECK(ligatures.state() == ligature_state::ADVANCE_MISMATCH);
        CHECK_FALSE(ligatures.active());
        CHECK(ligatures.problem().find("cell width") != std::string::npos);
        CHECK(ligatures.alternates().empty());
        shape_scratch scratch = {};
        std::string cells = {};
        CHECK_FALSE(ligatures.shape("->", cells, scratch));
    }

    TEST_CASE("code_ligatures - a font without calt, or with a damaged GSUB, gets no ligatures") {
        SUBCASE("no GSUB") {
            editor_test::ligature_font_options options = {};
            options.withGsub = false;
            const code_ligatures ligatures = test_font_ligatures(options);
            CHECK(ligatures.state() == ligature_state::NO_RULES);
            CHECK(ligatures.problem().empty());
        }
        SUBCASE("a damaged GSUB") {
            editor_test::ligature_font_options options = {};
            options.gsub = editor_test::build_gsub(editor_test::make_standard_calt());
            options.gsub[0] = std::byte{0x09};
            const code_ligatures ligatures = test_font_ligatures(options);
            CHECK(ligatures.state() == ligature_state::MALFORMED);
            CHECK(ligatures.problem().find("GSUB") != std::string::npos);
            shape_scratch scratch = {};
            std::string cells = {};
            CHECK_FALSE(ligatures.shape("==", cells, scratch));
        }
        SUBCASE("only lookups the kit skips") {
            editor_test::test_gsub table = editor_test::make_standard_calt();
            table.featureLookups = {9};
            editor_test::ligature_font_options options = {};
            options.gsub = editor_test::build_gsub(table);
            const code_ligatures ligatures = test_font_ligatures(options);
            CHECK(ligatures.state() == ligature_state::NO_RULES);
            CHECK(ligatures.skipped().size() == 1);
        }
    }

    TEST_CASE("code_ligatures - skipped lookups leave their glyphs alone and the rest replay") {
        editor_test::ligature_font_options options = {};
        options.calt.unsupportedLookup = true;
        const code_ligatures ligatures = test_font_ligatures(options);
        CHECK(ligatures.state() == ligature_state::ACTIVE);
        REQUIRE(ligatures.skipped().size() == 1);
        CHECK(ligatures.skipped()[0].type == 4);
        shape_scratch scratch = {};
        std::string cells = {};
        REQUIRE(ligatures.shape("->", cells, scratch));
        CHECK(codepoints(cells) == std::u32string{0xE000, 0xE001});
    }

    TEST_CASE("code_ligatures - alternates past the private use area turn ligatures off") {
        // 801 generations of eight glyphs: 6408 alternates, more than the 6400 private codepoints.
        editor_test::ligature_font_options options = {};
        options.gsub = editor_test::build_chained_generations_gsub(801);
        options.extraGlyphs = 8 * 801;
        const code_ligatures ligatures = test_font_ligatures(options);
        CHECK(ligatures.state() == ligature_state::TOO_MANY_GLYPHS);
        CHECK(ligatures.problem().find("private codepoints") != std::string::npos);

        // Fewer generations fit.
        options.gsub = editor_test::build_chained_generations_gsub(3);
        options.extraGlyphs = 8 * 3;
        const code_ligatures fitting = test_font_ligatures(options);
        CHECK(fitting.state() == ligature_state::ACTIVE);
        CHECK(fitting.alternates().size() == 24);
    }

    TEST_CASE("code_ligatures - the closure stops at the private codepoints there are, to the alternate") {
        // '~' maps to the last glyph, and one substitution turns every extra glyph into the one before it: a chain
        // of 'extra' alternates down to the mark, found one per walk step whichever order the pairs come in.
        const auto descending = [](u16 extra) {
            editor_test::ligature_font_options options = {};
            options.extraGlyphs = extra;
            const u16 last = static_cast<u16>(glyph_id(ligature_glyph::COUNT) + extra - 1u);
            options.tildeGlyph = last;
            editor_test::test_gsub table = {};
            editor_test::test_lookup lookup = {};
            lookup.subtables = {editor_test::single_format1_range(glyph_id(ligature_glyph::COUNT), last, 0xFFFF)};
            table.lookups = {lookup};
            table.featureLookups = {0};
            options.gsub = editor_test::build_gsub(table);
            return test_font_ligatures(options);
        };
        const code_ligatures fitting = descending(6400);
        REQUIRE(fitting.state() == ligature_state::ACTIVE);
        CHECK(fitting.alternates().size() == 6400);
        CHECK(fitting.alternates().front().glyph == glyph_id(ligature_glyph::MARK));
        CHECK(fitting.alternates().back().codepoint == LAST_PRIVATE_CODEPOINT);

        const code_ligatures past = descending(6401);
        CHECK(past.state() == ligature_state::TOO_MANY_GLYPHS);
        CHECK(past.problem().find("6400 private codepoints") != std::string::npos);
        CHECK(past.alternates().empty());

        // A chain through every glyph a font can have ends as soon as it passes the private codepoints (a fixpoint
        // over the pairs, listed in ascending input order, would add one glyph per pass over all of them).
        const code_ligatures longest = descending(static_cast<u16>(0xFFFF - glyph_id(ligature_glyph::COUNT)));
        CHECK(longest.font().glyph_count() == 0xFFFF);
        CHECK(longest.state() == ligature_state::TOO_MANY_GLYPHS);
    }

    TEST_CASE("code_ligatures - a private-use character an alternate is baked under shapes as U+FFFD") {
        const code_ligatures ligatures = test_font_ligatures();
        REQUIRE(ligatures.alternates().size() == 4);
        CHECK(ligatures.masked(0xE000));
        CHECK(ligatures.masked(0xE003));
        CHECK_FALSE(ligatures.masked(0xE004));
        CHECK_FALSE(ligatures.masked(0xDFFF));
        CHECK_FALSE(ligatures.masked(U'-'));
        shape_scratch scratch = {};
        std::string cells = {};
        SUBCASE("alone, although no rule changes anything") {
            REQUIRE(ligatures.shape("\xEE\x80\x81", cells, scratch));
            CHECK(codepoints(cells) == std::u32string{REPLACEMENT_CHARACTER});
        }
        SUBCASE("among ligatures") {
            REQUIRE(ligatures.shape("x\xEE\x80\x83->", cells, scratch));
            CHECK(codepoints(cells) == std::u32string{U'x', REPLACEMENT_CHARACTER, 0xE000, 0xE001});
        }
        SUBCASE("past the alternates the font has, a character it draws with its fallback anyway") {
            CHECK_FALSE(ligatures.shape("\xEE\x80\x84", cells, scratch));
            CHECK(cells.empty());
        }
        // Without active ligatures nothing is baked under the private codepoints.
        const code_ligatures inactive = {};
        CHECK_FALSE(inactive.masked(0xE000));
    }

    TEST_CASE("code_ligatures - a run the rules need too much work for draws plainly") {
        // Lookup 0 turns "=" into "!="; lookup 1's 100 records call lookup 1 again at every "-" (10^14 calls).
        editor_test::test_gsub table = {};
        editor_test::test_lookup single = {};
        single.subtables = {editor_test::single_format1(
          {glyph_id(ligature_glyph::EQUAL)},
          static_cast<u16>(glyph_id(ligature_glyph::EXCLAM_EQUAL_LIGA) - glyph_id(ligature_glyph::EQUAL))
        )};
        editor_test::test_lookup chain = {};
        chain.type = GSUB_CHAINED_CONTEXT;
        chain.subtables = {editor_test::chain_format3(
          {},
          {{glyph_id(ligature_glyph::HYPHEN)}},
          {},
          std::vector<editor_test::test_record>(100, editor_test::test_record{0, 1})
        )};
        table.lookups = {single, chain};
        table.featureLookups = {0, 1};
        editor_test::ligature_font_options options = {};
        options.gsub = editor_test::build_gsub(table);
        const code_ligatures ligatures = test_font_ligatures(options);
        REQUIRE(ligatures.active());
        shape_scratch scratch = {};
        std::string cells = {};
        REQUIRE(ligatures.shape("x=", cells, scratch));
        CHECK(codepoints(cells) == std::u32string{U'x', 0xE000});
        cells.clear();
        CHECK_FALSE(ligatures.shape("x=-", cells, scratch));
        CHECK(cells.empty());
    }

    TEST_CASE("code_ligatures - a lookup skipped for its subtable format brings in no alternate") {
        // Lookup 0 calls lookup 1 ('a' into the two-cell glyph) but has a subtable of an undefined format, so it is
        // skipped: the two-cell glyph is never reachable, and the advance check has nothing to refuse. Lookup 2, the
        // feature's other lookup, turns "=" into "!=" and still replays.
        const u16 letterA = glyph_id(ligature_glyph::LETTER_A);
        std::vector<std::byte> undefined = editor_test::chain_format3({}, {{letterA}}, {}, {});
        undefined[1] = std::byte{4};
        editor_test::test_gsub table = {};
        editor_test::test_lookup chain = {};
        chain.type = GSUB_CHAINED_CONTEXT;
        chain.subtables = {
            editor_test::chain_format3({}, {{letterA}}, {}, {{0, 1}}),
            undefined,
        };
        editor_test::test_lookup single = {};
        single.subtables = {editor_test::single_format1(
          {glyph_id(ligature_glyph::LETTER_A)},
          static_cast<u16>(glyph_id(ligature_glyph::BAD_WIDE) - glyph_id(ligature_glyph::LETTER_A))
        )};
        editor_test::test_lookup equals = {};
        equals.subtables = {editor_test::single_format1(
          {glyph_id(ligature_glyph::EQUAL)},
          static_cast<u16>(glyph_id(ligature_glyph::EXCLAM_EQUAL_LIGA) - glyph_id(ligature_glyph::EQUAL))
        )};
        table.lookups = {chain, single, equals};
        table.featureLookups = {0, 2};
        editor_test::ligature_font_options options = {};
        options.gsub = editor_test::build_gsub(table);
        const code_ligatures ligatures = test_font_ligatures(options);
        CHECK(ligatures.state() == ligature_state::ACTIVE);
        CHECK(ligatures.problem().empty());
        REQUIRE(ligatures.skipped().size() == 1);
        CHECK(ligatures.skipped()[0].reason == skip_reason::SUBTABLE_FORMAT);
        const std::vector<alternate_glyph> alternates(ligatures.alternates().begin(), ligatures.alternates().end());
        CHECK(alternates == std::vector<alternate_glyph>{{glyph_id(ligature_glyph::EXCLAM_EQUAL_LIGA), 0xE000}});
        shape_scratch scratch = {};
        std::string cells = {};
        CHECK_FALSE(ligatures.shape("a", cells, scratch));
        REQUIRE(ligatures.shape("a=", cells, scratch));
        CHECK(codepoints(cells) == std::u32string{U'a', 0xE000});
    }

    TEST_CASE("code_ligatures - moves keep the rules") {
        code_ligatures first = test_font_ligatures();
        code_ligatures second = std::move(first);
        shape_scratch scratch = {};
        std::string cells = {};
        CHECK(second.shape("==", cells, scratch));
        code_ligatures third = {};
        CHECK(third.state() == ligature_state::NO_RULES);
        third = std::move(second);
        CHECK(third.active());
    }

    TEST_CASE("code_ligatures - the bundled Fira Code 6.2 replays its calt and every sample keeps its advances") {
        const std::filesystem::path folder = editor_test::bundled_font_folder();
        const code_ligatures ligatures =
          build_from(editor_test::read_file_bytes(editor_test::bundled_font_file(folder, "FiraCode", "Regular")));
        REQUIRE(ligatures.state() == ligature_state::ACTIVE);
        // Phase 0 counted 191 glyphs calt can output; the closure over the baked characters is a subset of them.
        CHECK(ligatures.alternates().size() > 50);
        CHECK(ligatures.alternates().size() <= 191);
        // The one type 2 lookup (U+2E3A, U+2E3B) is skipped.
        bool multiple = false;
        for (const skipped_lookup &skipped : ligatures.skipped()) {
            multiple = multiple || skipped.type == 2;
        }
        CHECK(multiple);

        shape_scratch scratch = {};
        for (const std::string_view sample : FIRA_SAMPLES) {
            CAPTURE(sample);
            std::string cells = {};
            REQUIRE(ligatures.shape(sample, cells, scratch));
            const std::u32string shaped = codepoints(cells);
            const std::u32string plain = codepoints(sample);
            REQUIRE(shaped.size() == plain.size());
            CHECK(shaped != plain);
            for (usize cell = 0; cell < plain.size(); ++cell) {
                CAPTURE(cell);
                const u16 before = ligatures.font().glyph_for(plain[cell]);
                const u16 after = glyph_of_cell(ligatures, shaped[cell]);
                CHECK(ligatures.font().advance(after) == ligatures.font().advance(before));
            }
        }
    }

    TEST_CASE("code_ligatures - the bundled code fonts shape dense code well inside their replay work") {
        // Runs where every glyph starts rules (long runs of operators, and the ligatures code is full of) take less
        // than a quarter of glyph_substitution's budget, so only a hostile table ever reaches it.
        const std::string equals(120, '=');
        const std::string hyphens(120, '-');
        const std::string operators = "a <!-- b --> c <=> d ==> e <== f |=> g <|> h ||= i &&= j ::= k ... l !== m ->>";
        const std::array<std::string_view, 3> texts = {equals, hyphens, operators};
        const std::filesystem::path folder = editor_test::bundled_font_folder();
        for (const std::string_view stem : {"FiraCode", "JetBrainsMono"}) {
            CAPTURE(stem);
            const code_ligatures ligatures =
              build_from(editor_test::read_file_bytes(editor_test::bundled_font_file(folder, stem, "Regular")));
            REQUIRE(ligatures.active());
            for (const std::string_view text : texts) {
                CAPTURE(text);
                std::vector<u16> glyphs = {};
                for (const char32_t character : codepoints(text)) {
                    glyphs.push_back(ligatures.glyph_of(character));
                }
                CHECK(ligatures.rules().apply(glyphs, replay_work_budget(glyphs.size()) / 4));
            }
        }
    }

    TEST_CASE("code_ligatures - the bundled JetBrains Mono 2.304 fits the subset and keeps its advances") {
        // Its calt keeps every cell too (spacers and one-cell pieces), so the advance check lets it replay (3.16.2).
        const std::filesystem::path folder = editor_test::bundled_font_folder();
        const code_ligatures ligatures =
          build_from(editor_test::read_file_bytes(editor_test::bundled_font_file(folder, "JetBrainsMono", "Regular")));
        REQUIRE(ligatures.state() == ligature_state::ACTIVE);
        CHECK(ligatures.problem().empty());
        CHECK_FALSE(ligatures.alternates().empty());
        shape_scratch scratch = {};
        for (const std::string_view sample : {"->", "==", "!=", "=>", "<=", ">="}) {
            CAPTURE(sample);
            std::string cells = {};
            REQUIRE(ligatures.shape(sample, cells, scratch));
            const std::u32string shaped = codepoints(cells);
            const std::u32string plain = codepoints(sample);
            REQUIRE(shaped.size() == plain.size());
            for (usize cell = 0; cell < plain.size(); ++cell) {
                const u16 before = ligatures.font().glyph_for(plain[cell]);
                const u16 after = glyph_of_cell(ligatures, shaped[cell]);
                CHECK(ligatures.font().advance(after) == ligatures.font().advance(before));
            }
        }
    }
}
