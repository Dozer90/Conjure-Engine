#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"

#include "kit/text/ligature_test_font.h"

#include "editor/kit/text/byte_reader.h"
#include "editor/kit/text/glyph_substitution.h"
#include "editor/kit/text/opentype_font.h"

#include <span>
#include <string>
#include <vector>

// glyph_substitution.h (private): the calt replay over hand-built GSUB tables (docs/design/04b_editor_widget_kit.md
// 3.16.10): lookup types 1, 6 (formats 1 to 3) and 7, the lookup flags, the subset's skipped lookups and every check
// that turns a damaged table away.

using namespace conjure;
using namespace conjure::editor::kit::text;
using editor_test::glyph_id;
using editor_test::ligature_glyph;

namespace {
    constexpr u32 CALT = opentype_tag("calt");
    constexpr u16 GLYPHS = glyph_id(ligature_glyph::COUNT);

    constexpr u16 EXCLAM = glyph_id(ligature_glyph::EXCLAM);
    constexpr u16 HYPHEN = glyph_id(ligature_glyph::HYPHEN);
    constexpr u16 EQUAL = glyph_id(ligature_glyph::EQUAL);
    constexpr u16 GREATER = glyph_id(ligature_glyph::GREATER);
    constexpr u16 LETTER_A = glyph_id(ligature_glyph::LETTER_A);
    constexpr u16 LETTER_X = glyph_id(ligature_glyph::LETTER_X);
    constexpr u16 LIG = glyph_id(ligature_glyph::LIG);
    constexpr u16 HYPHEN_GREATER_LIGA = glyph_id(ligature_glyph::HYPHEN_GREATER_LIGA);
    constexpr u16 EQUAL_EQUAL_LIGA = glyph_id(ligature_glyph::EQUAL_EQUAL_LIGA);
    constexpr u16 EXCLAM_EQUAL_LIGA = glyph_id(ligature_glyph::EXCLAM_EQUAL_LIGA);
    constexpr u16 BAD_WIDE = glyph_id(ligature_glyph::BAD_WIDE);
    constexpr u16 MARK = glyph_id(ligature_glyph::MARK);

    [[nodiscard]] glyph_substitution load_ok(const std::vector<std::byte> &gsub, bool withGdef = true) {
        const std::vector<std::byte> gdef = withGdef ? editor_test::build_gdef() : std::vector<std::byte>();
        core::result<glyph_substitution> loaded = glyph_substitution::load(gsub, gdef, GLYPHS, CALT);
        CONJURE_REQUIRE_OK(loaded);
        return std::move(loaded).value();
    }

    [[nodiscard]] std::vector<u16> replay(const glyph_substitution &substitution, std::vector<u16> glyphs) {
        CHECK(substitution.apply(glyphs));
        return glyphs;
    }

    /// <summary>
    /// The message of a load that must fail with INVALID_ARGUMENT.
    /// </summary>
    [[nodiscard]] std::string refusal(const std::vector<std::byte> &gsub, const std::vector<std::byte> &gdef = {}) {
        const core::result<glyph_substitution> loaded = glyph_substitution::load(gsub, gdef, GLYPHS, CALT);
        REQUIRE_FALSE(loaded.has_value());
        CHECK(loaded.get_error().is(core::error_code::INVALID_ARGUMENT));
        return std::string(loaded.get_error().message());
    }

    void write_u16(std::vector<std::byte> &data, usize offset, u32 value) {
        data[offset] = static_cast<std::byte>((value >> 8) & 0xFFu);
        data[offset + 1] = static_cast<std::byte>(value & 0xFFu);
    }

    /// <summary>
    /// The offset of a lookup in a GSUB table built by build_gsub.
    /// </summary>
    [[nodiscard]] usize lookup_offset(const std::vector<std::byte> &gsub, u16 index) {
        const usize lookupList = read_u16(gsub, 8);
        return lookupList + read_u16(gsub, lookupList + 2 + static_cast<usize>(index) * 2);
    }

    /// <summary>
    /// A table whose feature is one lookup of one subtable.
    /// </summary>
    [[nodiscard]] std::vector<std::byte> one_lookup(u16 type, std::vector<std::byte> subtable, u16 flag = 0) {
        editor_test::test_gsub table = {};
        editor_test::test_lookup lookup = {};
        lookup.type = type;
        lookup.flag = flag;
        lookup.subtables = {std::move(subtable)};
        table.lookups = {lookup};
        table.featureLookups = {0};
        return editor_test::build_gsub(table);
    }

    /// <summary>
    /// Points every entry of a u16 offset array at what its first entry names: one structure listed 'count' times,
    /// as a hostile font can list it.
    /// </summary>
    void alias_offsets(std::vector<std::byte> &data, usize array, usize count) {
        const u16 first = read_u16(data, array);
        for (usize entry = 1; entry < count; ++entry) {
            write_u16(data, array + entry * 2, first);
        }
    }

    /// <summary>
    /// A lookup that lists its first subtable 'count' times (the others are 2-byte placeholders, aliased away).
    /// </summary>
    [[nodiscard]] editor_test::test_lookup repeated_subtable(u16 type, std::vector<std::byte> subtable, usize count) {
        editor_test::test_lookup lookup = {};
        lookup.type = type;
        lookup.subtables.assign(count, std::vector<std::byte>(2));
        lookup.subtables[0] = std::move(subtable);
        return lookup;
    }

    /// <summary>
    /// Aliases the subtables of a lookup built by repeated_subtable to its first.
    /// </summary>
    void alias_subtables(std::vector<std::byte> &gsub, u16 lookup) {
        const usize start = lookup_offset(gsub, lookup);
        alias_offsets(gsub, start + 6, read_u16(gsub, start + 4));
    }

    /// <summary>
    /// Aliases the rules of the first rule set of a lookup's first subtable (a chained format 1 subtable) to its
    /// first rule.
    /// </summary>
    void alias_rules(std::vector<std::byte> &gsub, u16 lookup) {
        const usize start = lookup_offset(gsub, lookup);
        const usize subtable = start + read_u16(gsub, start + 6);
        const usize set = subtable + read_u16(gsub, subtable + 6);
        alias_offsets(gsub, set + 2, read_u16(gsub, set));
    }

    /// <summary>
    /// A rule set of 'count' rules, the first 'rule' and the others empty placeholders (to be aliased to it).
    /// </summary>
    [[nodiscard]] std::vector<editor_test::test_chain_rule> repeated_rule(
      editor_test::test_chain_rule rule,
      usize count
    ) {
        std::vector<editor_test::test_chain_rule> rules(count, editor_test::test_chain_rule{});
        rules[0] = std::move(rule);
        return rules;
    }

    /// <summary>
    /// A chained format 3 subtable whose one input position is covered by one range of glyphs, without records.
    /// </summary>
    [[nodiscard]] std::vector<std::byte> chain_over_range(u16 first, u16 last) {
        std::vector<std::byte> subtable(12, std::byte{0});
        write_u16(subtable, 0, 3);      // format
        write_u16(subtable, 4, 1);      // inputGlyphCount
        write_u16(subtable, 6, 12);     // the input coverage, right after the record count
        const std::vector<std::byte> coverage = editor_test::coverage_format2({{first, last}});
        subtable.insert(subtable.end(), coverage.begin(), coverage.end());
        return subtable;
    }

    /// <summary>
    /// A GSUB table whose default language system names 'features' calt features, all one feature table listing
    /// lookup 0 (a single substitution) 'entries' times.
    /// </summary>
    [[nodiscard]] std::vector<std::byte> repeated_features(u16 features, u16 entries) {
        std::vector<std::byte> gsub(10, std::byte{0});
        const auto put = [&gsub](u32 value) {
            gsub.push_back(static_cast<std::byte>((value >> 8) & 0xFFu));
            gsub.push_back(static_cast<std::byte>(value & 0xFFu));
        };
        write_u16(gsub, 0, 1);
        // The script list: DFLT, its default language system naming features 0 to features - 1.
        write_u16(gsub, 4, static_cast<u32>(gsub.size()));
        put(1);
        put(opentype_tag("DFLT") >> 16);
        put(opentype_tag("DFLT") & 0xFFFFu);
        put(8);                         // the script, from the script list
        put(4);                         // its default language system, from the script
        put(0);                         // langSysCount
        put(0);                         // lookupOrderOffset
        put(0xFFFF);                    // requiredFeatureIndex
        put(features);
        for (u32 feature = 0; feature < features; ++feature) {
            put(feature);
        }
        // The lookup list (before the feature list, whose last table may be large): one single substitution.
        const usize lookupList = gsub.size();
        write_u16(gsub, 8, static_cast<u32>(lookupList));
        put(1);
        put(4);
        put(GSUB_SINGLE);
        put(0);                         // lookupFlag
        put(1);
        put(8);
        const std::vector<std::byte> subtable = editor_test::single_format1({HYPHEN}, 1);
        gsub.insert(gsub.end(), subtable.begin(), subtable.end());
        // The feature list: every record calt, every one the same feature table.
        const usize featureList = gsub.size();
        write_u16(gsub, 6, static_cast<u32>(featureList));
        put(features);
        const usize featureTable = 2 + static_cast<usize>(features) * 6;
        for (u32 feature = 0; feature < features; ++feature) {
            put(CALT >> 16);
            put(CALT & 0xFFFFu);
            put(static_cast<u32>(featureTable));
        }
        put(0);                         // featureParamsOffset
        put(entries);
        for (u32 entry = 0; entry < entries; ++entry) {
            put(0);
        }
        return gsub;
    }
}

TEST_SUITE("editor/kit/text/glyph_substitution") {
    TEST_CASE("glyph_substitution - the standard calt loads in lookup-list order and is not empty") {
        const glyph_substitution substitution = load_ok(editor_test::build_gsub(editor_test::make_standard_calt()));
        CHECK_FALSE(substitution.empty());
        const std::vector<u16> lookups(substitution.feature_lookups().begin(), substitution.feature_lookups().end());
        CHECK(lookups == std::vector<u16>{0, 1, 2});
        CHECK(substitution.skipped().empty());
    }

    TEST_CASE("glyph_substitution - replays chained formats 1, 2 and 3, single formats 1 and 2 and an extension") {
        const glyph_substitution substitution = load_ok(editor_test::build_gsub(editor_test::make_standard_calt()));
        SUBCASE("-> through format 3 and an extension lookup") {
            CHECK(replay(substitution, {HYPHEN, GREATER}) == std::vector<u16>{LIG, HYPHEN_GREATER_LIGA});
        }
        SUBCASE("--> stays plain: a format 1 ignore rule consumes the second hyphen") {
            CHECK(replay(substitution, {HYPHEN, HYPHEN, GREATER}) == std::vector<u16>{HYPHEN, HYPHEN, GREATER});
        }
        SUBCASE("!= through format 2 classes and a format 1 delta") {
            CHECK(replay(substitution, {EXCLAM, EQUAL}) == std::vector<u16>{LIG, EXCLAM_EQUAL_LIGA});
        }
        SUBCASE("!== keeps its last equals sign") {
            const std::vector<u16> expected = {LIG, EXCLAM_EQUAL_LIGA, EQUAL};
            CHECK(replay(substitution, {EXCLAM, EQUAL, EQUAL}) == expected);
        }
        SUBCASE("== through a format 2 substitution with range coverage") {
            CHECK(replay(substitution, {EQUAL, EQUAL}) == std::vector<u16>{LIG, EQUAL_EQUAL_LIGA});
        }
        SUBCASE("IgnoreMarks skips a mark between the two signs") {
            CHECK(replay(substitution, {EQUAL, MARK, EQUAL}) == std::vector<u16>{LIG, MARK, EQUAL_EQUAL_LIGA});
        }
        SUBCASE("a run in the middle of other glyphs") {
            const std::vector<u16> expected = {LETTER_X, LIG, HYPHEN_GREATER_LIGA, LETTER_X};
            CHECK(replay(substitution, {LETTER_X, HYPHEN, GREATER, LETTER_X}) == expected);
        }
        SUBCASE("glyphs the rules do not know stay") {
            CHECK(replay(substitution, {LETTER_A, LETTER_X}) == std::vector<u16>{LETTER_A, LETTER_X});
            CHECK(replay(substitution, {}).empty());
        }
        SUBCASE("NO_GLYPH matches nothing and breaks a context") {
            CHECK(replay(substitution, {HYPHEN, NO_GLYPH, GREATER}) == std::vector<u16>{HYPHEN, NO_GLYPH, GREATER});
        }
    }

    TEST_CASE("glyph_substitution - without GDEF the mark is not skipped") {
        const glyph_substitution substitution =
          load_ok(editor_test::build_gsub(editor_test::make_standard_calt()), false);
        CHECK(replay(substitution, {EQUAL, MARK, EQUAL}) == std::vector<u16>{EQUAL, MARK, EQUAL});
    }

    TEST_CASE("glyph_substitution - single_substitutions lists every pair of the replayed single lookups") {
        const glyph_substitution substitution = load_ok(editor_test::build_gsub(editor_test::make_standard_calt()));
        const std::vector<single_substitution> pairs = substitution.single_substitutions();
        const std::vector<single_substitution> expected = {
            {EXCLAM, LIG},
            {HYPHEN, LIG},
            {EQUAL, LIG},
            {EQUAL, EXCLAM_EQUAL_LIGA},
            {GREATER, HYPHEN_GREATER_LIGA},
            {EQUAL, EQUAL_EQUAL_LIGA},
        };
        CHECK(pairs == expected);

        // The wide alternate's lookups are reached only when the feature lists them.
        editor_test::standard_calt_options options = {};
        options.wideAlternate = true;
        const glyph_substitution wide = load_ok(editor_test::build_gsub(editor_test::make_standard_calt(options)));
        const std::vector<single_substitution> widePairs = wide.single_substitutions();
        CHECK(widePairs.size() == expected.size() + 1);
        CHECK(widePairs.back() == single_substitution{LETTER_A, BAD_WIDE});
        CHECK(replay(wide, {LETTER_A, EXCLAM}) == std::vector<u16>{BAD_WIDE, EXCLAM});
    }

    TEST_CASE("glyph_substitution - an absent table, script or feature gives an empty substitution") {
        SUBCASE("no GSUB table") {
            const core::result<glyph_substitution> loaded = glyph_substitution::load({}, {}, GLYPHS, CALT);
            CONJURE_REQUIRE_OK(loaded);
            CHECK(loaded.value().empty());
            CHECK(loaded.value().feature_lookups().empty());
        }
        SUBCASE("another script than DFLT and latn") {
            editor_test::test_gsub table = editor_test::make_standard_calt();
            table.script = "cyrl";
            CHECK(load_ok(editor_test::build_gsub(table)).empty());
        }
        SUBCASE("another feature") {
            editor_test::test_gsub table = editor_test::make_standard_calt();
            table.feature = "liga";
            CHECK(load_ok(editor_test::build_gsub(table)).empty());
        }
        SUBCASE("a feature without lookups") {
            editor_test::test_gsub table = editor_test::make_standard_calt();
            table.featureLookups.clear();
            CHECK(load_ok(editor_test::build_gsub(table)).empty());
        }
    }

    TEST_CASE("glyph_substitution - latn serves when DFLT is absent, and duplicate feature entries apply once") {
        editor_test::test_gsub table = editor_test::make_standard_calt();
        table.script = "latn";
        table.featureLookups = {2, 0, 1, 0};
        const glyph_substitution substitution = load_ok(editor_test::build_gsub(table));
        const std::vector<u16> lookups(substitution.feature_lookups().begin(), substitution.feature_lookups().end());
        CHECK(lookups == std::vector<u16>{0, 1, 2});
        CHECK(replay(substitution, {HYPHEN, GREATER}) == std::vector<u16>{LIG, HYPHEN_GREATER_LIGA});
    }

    TEST_CASE("glyph_substitution - lookups outside the subset are skipped and the rest still apply") {
        SUBCASE("a ligature lookup (type 4)") {
            editor_test::standard_calt_options options = {};
            options.unsupportedLookup = true;
            const glyph_substitution substitution =
              load_ok(editor_test::build_gsub(editor_test::make_standard_calt(options)));
            REQUIRE(substitution.skipped().size() == 1);
            CHECK(substitution.skipped()[0] == skipped_lookup{9, 4, skip_reason::LOOKUP_TYPE});
            CHECK(replay(substitution, {EQUAL, EQUAL}) == std::vector<u16>{LIG, EQUAL_EQUAL_LIGA});
        }
        SUBCASE("a mark filtering set") {
            const std::vector<std::byte> gsub =
              one_lookup(GSUB_SINGLE, editor_test::single_format1({HYPHEN}, 1), 0x0010);
            const glyph_substitution substitution = load_ok(gsub);
            REQUIRE(substitution.skipped().size() == 1);
            CHECK(substitution.skipped()[0] == skipped_lookup{0, GSUB_SINGLE, skip_reason::MARK_FILTERING});
            CHECK(substitution.empty());
            CHECK(replay(substitution, {HYPHEN}) == std::vector<u16>{HYPHEN});
        }
        SUBCASE("a mark attachment class") {
            const glyph_substitution substitution =
              load_ok(one_lookup(GSUB_SINGLE, editor_test::single_format1({HYPHEN}, 1), 0x0100));
            REQUIRE(substitution.skipped().size() == 1);
            CHECK(substitution.skipped()[0].reason == skip_reason::MARK_FILTERING);
        }
        SUBCASE("a subtable format the specification does not define") {
            std::vector<std::byte> subtable = editor_test::single_format1({HYPHEN}, 1);
            write_u16(subtable, 0, 9);
            const glyph_substitution substitution = load_ok(one_lookup(GSUB_SINGLE, subtable));
            REQUIRE(substitution.skipped().size() == 1);
            CHECK(substitution.skipped()[0] == skipped_lookup{0, GSUB_SINGLE, skip_reason::SUBTABLE_FORMAT});
            CHECK(substitution.single_substitutions().empty());
        }
    }

    TEST_CASE("glyph_substitution - a chained rule that calls its own lookup terminates") {
        // Lookup 0 matches "-" and calls itself at the same position: the nesting stops at MAX_NESTED_LOOKUPS.
        const std::vector<std::byte> gsub = one_lookup(
          GSUB_CHAINED_CONTEXT,
          editor_test::chain_format3({}, {{HYPHEN}}, {}, {{0, 0}})
        );
        const glyph_substitution substitution = load_ok(gsub);
        CHECK(replay(substitution, {HYPHEN, HYPHEN}) == std::vector<u16>{HYPHEN, HYPHEN});
    }

    TEST_CASE("glyph_substitution - records that call their own lookup many times over run out of work promptly") {
        // Lookup 1 matches "-" and its 100 records each call lookup 1 again at the same place: 100 calls per level,
        // 8 levels deep, about 10^14 calls if nothing stopped them. Lookup 0, first in lookup-list order, turns "="
        // into "!=" before it.
        const std::vector<editor_test::test_record> records(100, editor_test::test_record{0, 1});
        editor_test::test_gsub table = {};
        editor_test::test_lookup single = {};
        single.subtables = {editor_test::single_format1({EQUAL}, static_cast<u16>(EXCLAM_EQUAL_LIGA - EQUAL))};
        editor_test::test_lookup chain = {};
        chain.type = GSUB_CHAINED_CONTEXT;
        chain.subtables = {editor_test::chain_format3({}, {{HYPHEN}}, {}, records)};
        table.lookups = {single, chain};
        table.featureLookups = {0, 1};
        const glyph_substitution substitution = load_ok(editor_test::build_gsub(table));

        // The run is abandoned part replayed; the caller draws its original glyphs.
        std::vector<u16> run = {EQUAL, HYPHEN, LETTER_X};
        CHECK_FALSE(substitution.apply(run));
        CHECK(run[0] == EXCLAM_EQUAL_LIGA);
        // A run the rule never starts on replays in full.
        CHECK(replay(substitution, {EQUAL, LETTER_X}) == std::vector<u16>{EXCLAM_EQUAL_LIGA, LETTER_X});
    }

    TEST_CASE("glyph_substitution - offsets that alias one rule many times over run out of work at replay") {
        // 50 subtable offsets name one chained subtable whose rule set names one rule 100 times: 5000 attempts at
        // each "-", each reading 31 glyphs of a 40-glyph run before it fails on the last look-ahead glyph.
        editor_test::test_chain_rule rule = {};
        rule.lookahead.assign(30, HYPHEN);
        rule.lookahead.push_back(GREATER);
        rule.records = {{0, 1}};
        editor_test::test_gsub table = {};
        editor_test::test_lookup single = {};
        single.subtables = {editor_test::single_format1({HYPHEN}, static_cast<u16>(LIG - HYPHEN))};
        std::vector<std::byte> chained = editor_test::chain_format1({HYPHEN}, {repeated_rule(rule, 100)});
        table.lookups = {repeated_subtable(GSUB_CHAINED_CONTEXT, std::move(chained), 50), single};
        table.featureLookups = {0};
        std::vector<std::byte> gsub = editor_test::build_gsub(table);
        alias_subtables(gsub, 0);
        alias_rules(gsub, 0);
        const glyph_substitution substitution = load_ok(gsub);

        std::vector<u16> run(40, HYPHEN);
        CHECK_FALSE(substitution.apply(run));
        // With the look-ahead's last glyph in place the first attempt matches; given the work, the run replays.
        std::vector<u16> matching(31, HYPHEN);
        matching.push_back(GREATER);
        CHECK(substitution.apply(matching, u64{1} << 24));
        CHECK(matching[0] == LIG);
    }

    TEST_CASE("glyph_substitution - apply spends at most the work it is given") {
        const glyph_substitution substitution = load_ok(editor_test::build_gsub(editor_test::make_standard_calt()));
        std::vector<u16> run = {HYPHEN, GREATER};
        CHECK_FALSE(substitution.apply(run, 3));
        run = {HYPHEN, GREATER};
        CHECK(substitution.apply(run, replay_work_budget(run.size())));
        CHECK(run == std::vector<u16>{LIG, HYPHEN_GREATER_LIGA});
        CHECK(replay_work_budget(0) == MIN_REPLAY_WORK);
        CHECK(replay_work_budget(1000) == 1000 * REPLAY_WORK_PER_GLYPH);
        CHECK(replay_work_budget(~usize{0}) == ~u64{0});
    }

    TEST_CASE("glyph_substitution - a table that needs more checking than MAX_LOAD_WORK is refused") {
        SUBCASE("one rule with 1100 records named 4000 times by one rule set") {
            editor_test::test_chain_rule rule = {};
            rule.records.assign(1100, editor_test::test_record{0, 1});
            editor_test::test_gsub table = {};
            editor_test::test_lookup chain = {};
            chain.type = GSUB_CHAINED_CONTEXT;
            chain.subtables = {editor_test::chain_format1({HYPHEN}, {repeated_rule(rule, 4000)})};
            editor_test::test_lookup single = {};
            single.subtables = {editor_test::single_format1({HYPHEN}, 1)};
            table.lookups = {chain, single};
            table.featureLookups = {0};
            std::vector<std::byte> gsub = editor_test::build_gsub(table);
            alias_rules(gsub, 0);
            CHECK(refusal(gsub).find("more checking") != std::string::npos);
        }
        SUBCASE("single substitutions over every glyph, one subtable named 70 times") {
            editor_test::test_gsub table = {};
            table.lookups = {repeated_subtable(GSUB_SINGLE, editor_test::single_format1_range(0, 65534, 0), 70)};
            table.featureLookups = {0};
            std::vector<std::byte> gsub = editor_test::build_gsub(table);
            alias_subtables(gsub, 0);
            const core::result<glyph_substitution> loaded = glyph_substitution::load(gsub, {}, 0xFFFF, CALT);
            REQUIRE_FALSE(loaded.has_value());
            CHECK(loaded.get_error().message().find("more checking") != std::string::npos);
        }
        SUBCASE("chained rules starting on every glyph, one subtable named 70 times") {
            editor_test::test_gsub table = {};
            table.lookups = {repeated_subtable(GSUB_CHAINED_CONTEXT, chain_over_range(0, 65534), 70)};
            table.featureLookups = {0};
            std::vector<std::byte> gsub = editor_test::build_gsub(table);
            alias_subtables(gsub, 0);
            const core::result<glyph_substitution> loaded = glyph_substitution::load(gsub, {}, 0xFFFF, CALT);
            REQUIRE_FALSE(loaded.has_value());
            CHECK(loaded.get_error().message().find("more checking") != std::string::npos);
        }
        SUBCASE("70 calt features listing one lookup 65535 times each") {
            CHECK(refusal(repeated_features(70, 0xFFFF)).find("more checking") != std::string::npos);
            // Two of them load, and the lookup is replayed once.
            const glyph_substitution substitution = load_ok(repeated_features(2, 0xFFFF));
            CHECK(substitution.feature_lookups().size() == 1);
            CHECK(replay(substitution, {HYPHEN}) == std::vector<u16>{EQUAL});
        }
    }

    TEST_CASE("glyph_substitution - lookups the records call are queued once however many records call them") {
        // One rule with 1000 records calling lookup 1, named 1000 times: a million records, each checked, while
        // what load() keeps grows with the lookups, not the records.
        editor_test::test_chain_rule rule = {};
        rule.records.assign(1000, editor_test::test_record{0, 1});
        editor_test::test_gsub table = {};
        editor_test::test_lookup chain = {};
        chain.type = GSUB_CHAINED_CONTEXT;
        chain.subtables = {editor_test::chain_format1({HYPHEN}, {repeated_rule(rule, 1000)})};
        editor_test::test_lookup single = {};
        single.subtables = {editor_test::single_format1({HYPHEN}, static_cast<u16>(LIG - HYPHEN))};
        table.lookups = {chain, single};
        table.featureLookups = {0};
        std::vector<std::byte> gsub = editor_test::build_gsub(table);
        alias_rules(gsub, 0);

        conjure::testing::allocation_scope allocations = {};
        core::result<glyph_substitution> loaded = glyph_substitution::load(gsub, {}, GLYPHS, CALT);
        const u64 allocated = allocations.allocated_bytes();
        CONJURE_REQUIRE_OK(loaded);
        CHECK(allocated < 64u * 1024u + gsub.size());
        CHECK(replay(loaded.value(), {HYPHEN, LETTER_X}) == std::vector<u16>{LIG, LETTER_X});
    }

    TEST_CASE("glyph_substitution - many lookup-list entries naming one small lookup cost a few bitset words each") {
        // 2000 entries of a font of 65535 glyphs, all one single substitution of "-": a bitset over the whole font
        // would be 8 KiB per entry.
        constexpr usize ENTRIES = 2000;
        editor_test::test_gsub table = {};
        table.lookups.assign(ENTRIES, editor_test::test_lookup{});
        table.lookups[0].subtables = {editor_test::single_format1({HYPHEN}, 1)};
        for (usize lookup = 0; lookup < ENTRIES; ++lookup) {
            table.featureLookups.push_back(static_cast<u16>(lookup));
        }
        std::vector<std::byte> gsub = editor_test::build_gsub(table);
        alias_offsets(gsub, static_cast<usize>(read_u16(gsub, 8)) + 2, ENTRIES);

        conjure::testing::allocation_scope allocations = {};
        core::result<glyph_substitution> loaded = glyph_substitution::load(gsub, {}, 0xFFFF, CALT);
        const u64 allocated = allocations.allocated_bytes();
        CONJURE_REQUIRE_OK(loaded);
        CHECK(allocated < 1024u * 1024u);
        // Every entry replays, in order: the first turns "-" into "=", and the others find no "-" left.
        CHECK(replay(loaded.value(), {HYPHEN}) == std::vector<u16>{EQUAL});
    }

    TEST_CASE("glyph_substitution - a lookup skipped for a later subtable's format brings in none of its records") {
        // Lookup 0's first subtable calls lookup 1 ('a' into the two-cell glyph); its second is a chained format 4,
        // which the specification does not define, so lookup 0 is skipped and its records never run.
        std::vector<std::byte> undefined = editor_test::chain_format3({}, {{LETTER_A}}, {}, {});
        write_u16(undefined, 0, 4);
        editor_test::test_gsub table = {};
        editor_test::test_lookup chain = {};
        chain.type = GSUB_CHAINED_CONTEXT;
        chain.subtables = {editor_test::chain_format3({}, {{LETTER_A}}, {}, {{0, 1}}), undefined};
        editor_test::test_lookup single = {};
        single.subtables = {editor_test::single_format1({LETTER_A}, static_cast<u16>(BAD_WIDE - LETTER_A))};
        table.lookups = {chain, single};
        table.featureLookups = {0};
        const glyph_substitution substitution = load_ok(editor_test::build_gsub(table));
        REQUIRE(substitution.skipped().size() == 1);
        CHECK(substitution.skipped()[0] == skipped_lookup{0, GSUB_CHAINED_CONTEXT, skip_reason::SUBTABLE_FORMAT});
        CHECK(substitution.empty());
        CHECK(substitution.single_substitutions().empty());
        CHECK(replay(substitution, {LETTER_A}) == std::vector<u16>{LETTER_A});

        // A lookup that is replayed still brings its records' lookups in.
        table.lookups[0].subtables.pop_back();
        const glyph_substitution replayed = load_ok(editor_test::build_gsub(table));
        CHECK(replayed.single_substitutions() == std::vector<single_substitution>{{LETTER_A, BAD_WIDE}});
    }

    TEST_CASE("glyph_substitution - a rule longer than MAX_RULE_INPUT never matches") {
        std::vector<std::vector<u16>> input(MAX_RULE_INPUT + 1, std::vector<u16>{HYPHEN});
        editor_test::test_gsub table = {};
        editor_test::test_lookup chain = {};
        chain.type = GSUB_CHAINED_CONTEXT;
        chain.subtables = {editor_test::chain_format3({}, input, {}, {{0, 1}})};
        editor_test::test_lookup single = {};
        single.subtables = {editor_test::single_format1({HYPHEN}, 1)};
        table.lookups = {chain, single};
        table.featureLookups = {0};
        const glyph_substitution substitution = load_ok(editor_test::build_gsub(table));
        const std::vector<u16> run(MAX_RULE_INPUT + 1, HYPHEN);
        CHECK(replay(substitution, run) == run);
    }

    TEST_CASE("glyph_substitution - a damaged table is refused with a sentence and never replayed") {
        const std::vector<std::byte> standard = editor_test::build_gsub(editor_test::make_standard_calt());
        SUBCASE("an unknown major version") {
            editor_test::test_gsub table = editor_test::make_standard_calt();
            table.majorVersion = 2;
            CHECK(refusal(editor_test::build_gsub(table)).find("version") != std::string::npos);
        }
        SUBCASE("cut short") {
            const std::vector<std::byte> header(standard.begin(), standard.begin() + 6);
            CHECK(refusal(header).find("cut short") != std::string::npos);
        }
        SUBCASE("a lookup list outside the table") {
            std::vector<std::byte> gsub = standard;
            write_u16(gsub, 8, static_cast<u32>(gsub.size() - 1));
            CHECK(refusal(gsub).find("lookup list") != std::string::npos);
        }
        SUBCASE("a lookup offset that points outside the table") {
            std::vector<std::byte> gsub = standard;
            const usize lookupList = read_u16(gsub, 8);
            write_u16(gsub, lookupList + 2, 0xFFF0);
            CHECK(refusal(gsub).find("lies outside the table") != std::string::npos);
        }
        SUBCASE("a feature that names a lookup the table does not have") {
            editor_test::test_gsub table = editor_test::make_standard_calt();
            table.featureLookups = {0, 40};
            CHECK(refusal(editor_test::build_gsub(table)).find("does not have") != std::string::npos);
        }
        SUBCASE("a coverage table of an unknown format") {
            std::vector<std::byte> subtable = editor_test::single_format1({HYPHEN}, 1);
            write_u16(subtable, 6, 3);
            CHECK(refusal(one_lookup(GSUB_SINGLE, subtable)).find("coverage") != std::string::npos);
        }
        SUBCASE("an unsorted coverage table") {
            const std::vector<std::byte> subtable = editor_test::single_format1({EQUAL, HYPHEN}, 1);
            CHECK(refusal(one_lookup(GSUB_SINGLE, subtable)).find("coverage") != std::string::npos);
        }
        SUBCASE("a substitute the font does not have") {
            const std::vector<std::byte> subtable = editor_test::single_format2({HYPHEN}, {GLYPHS}, false);
            CHECK(refusal(one_lookup(GSUB_SINGLE, subtable)).find("does not have") != std::string::npos);
            const std::vector<std::byte> delta = editor_test::single_format1({HYPHEN}, GLYPHS);
            CHECK(refusal(one_lookup(GSUB_SINGLE, delta)).find("does not have") != std::string::npos);
        }
        SUBCASE("a chained rule without input") {
            std::vector<std::byte> subtable = editor_test::chain_format3({}, {{HYPHEN}}, {}, {});
            write_u16(subtable, 4, 0);  // inputGlyphCount, after the format and an empty backtrack
            CHECK(refusal(one_lookup(GSUB_CHAINED_CONTEXT, subtable)).find("without input") != std::string::npos);
        }
        SUBCASE("a lookup record past the end of its rule's input") {
            const std::vector<std::byte> subtable = editor_test::chain_format3({}, {{HYPHEN}}, {}, {{1, 0}});
            CHECK(refusal(one_lookup(GSUB_CHAINED_CONTEXT, subtable)).find("past the end") != std::string::npos);
        }
        SUBCASE("a lookup record naming a lookup the table does not have") {
            const std::vector<std::byte> subtable = editor_test::chain_format3({}, {{HYPHEN}}, {}, {{0, 7}});
            CHECK(refusal(one_lookup(GSUB_CHAINED_CONTEXT, subtable)).find("does not have") != std::string::npos);
        }
        SUBCASE("a chained rule whose records run past the table") {
            // An empty rule: its set at 8 (format, coverage, one set), the rule at 12, its record count at 18.
            std::vector<std::byte> subtable = editor_test::chain_format1({HYPHEN}, {{editor_test::test_chain_rule{}}});
            REQUIRE(read_u16(subtable, 18) == 0);
            write_u16(subtable, 18, 0xFFFF);
            const std::string message = refusal(one_lookup(GSUB_CHAINED_CONTEXT, subtable));
            CHECK(message.find("chained rule that lies outside the table") != std::string::npos);
        }
        SUBCASE("a chained rule set outside the table") {
            std::vector<std::byte> subtable = editor_test::chain_format1({HYPHEN}, {{editor_test::test_chain_rule{}}});
            write_u16(subtable, 6, 0xFFF0);   // the offset of the only rule set
            CHECK(refusal(one_lookup(GSUB_CHAINED_CONTEXT, subtable)).find("outside") != std::string::npos);
        }
        SUBCASE("a damaged class definition") {
            editor_test::test_class_definition classes = {};
            classes.format = 7;
            const std::vector<std::byte> subtable =
              editor_test::chain_format2({HYPHEN}, classes, classes, classes, {{}});
            CHECK(refusal(one_lookup(GSUB_CHAINED_CONTEXT, subtable)).find("class") != std::string::npos);
        }
        SUBCASE("an extension that wraps another extension") {
            editor_test::test_gsub table = editor_test::make_standard_calt();
            const usize lookup = lookup_offset(editor_test::build_gsub(table), 5);
            std::vector<std::byte> gsub = editor_test::build_gsub(table);
            const usize extension = lookup + read_u16(gsub, lookup + 6);
            write_u16(gsub, extension + 2, GSUB_EXTENSION);
            CHECK(refusal(gsub).find("extension") != std::string::npos);
        }
        SUBCASE("extension subtables that wrap different lookup types") {
            editor_test::test_gsub table = {};
            editor_test::test_lookup lookup = {};
            lookup.viaExtension = true;
            lookup.subtables = {editor_test::single_format1({HYPHEN}, 1), editor_test::single_format1({EQUAL}, 1)};
            table.lookups = {lookup};
            table.featureLookups = {0};
            std::vector<std::byte> gsub = editor_test::build_gsub(table);
            const usize start = lookup_offset(gsub, 0);
            const usize second = start + read_u16(gsub, start + 8);
            write_u16(gsub, second + 2, GSUB_CHAINED_CONTEXT);
            CHECK(refusal(gsub).find("different lookup types") != std::string::npos);
        }
        SUBCASE("a damaged GDEF table") {
            std::vector<std::byte> gdef = editor_test::build_gdef();
            write_u16(gdef, 12, 5);     // the glyph class definition's format
            CHECK(refusal(standard, gdef).find("GDEF") != std::string::npos);
            CHECK(refusal(standard, std::vector<std::byte>(4)).find("GDEF") != std::string::npos);
        }
    }

    TEST_CASE("glyph_substitution - a font without glyphs is refused") {
        const std::vector<std::byte> gsub = editor_test::build_gsub(editor_test::make_standard_calt());
        const core::result<glyph_substitution> loaded = glyph_substitution::load(gsub, {}, 0, CALT);
        CONJURE_CHECK_ERROR(loaded, core::error_code::INVALID_ARGUMENT);
    }

    TEST_CASE("glyph_substitution - moves keep the compiled lookups") {
        glyph_substitution first = load_ok(editor_test::build_gsub(editor_test::make_standard_calt()));
        glyph_substitution second = std::move(first);
        CHECK(replay(second, {HYPHEN, GREATER}) == std::vector<u16>{LIG, HYPHEN_GREATER_LIGA});
        glyph_substitution third = {};
        CHECK(third.empty());
        third = std::move(second);
        CHECK(replay(third, {EQUAL, EQUAL}) == std::vector<u16>{LIG, EQUAL_EQUAL_LIGA});
    }
}
