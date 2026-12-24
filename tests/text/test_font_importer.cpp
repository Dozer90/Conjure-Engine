#include "conjure/testing/doctest.h"
#include "conjure/testing/truetype_builder.h"
#include "text_test_support.h"

#include "conjure/text/font_check.h"
#include "conjure/text/font_document.h"
#include "conjure/text/opentype_font.h"
#include "conjure/text/register.h"
#include "conjure/text/text_layout.h"

#include "conjure/assets/asset_types.h"
#include "conjure/core/json/document.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

// The font importers (docs/design/19_ui_system.md 12.1.5, 12.1.10, 12.1.14, 21.1): a font document cooks the metrics
// the reader computes (character map, advances, kerning, line metrics) for the characters of its glyph sets, with the
// face's program and the licence record; a font file keeps its facts; a licence text is checked to be UTF-8; and each
// refusal names the file.

using namespace conjure;
using namespace conjure::text;
using namespace conjure::text::testing;
using conjure::testing::glyph_id;
using conjure::testing::ligature_font_options;
using conjure::testing::ligature_glyph;
using conjure::testing::make_ligature_font;
using conjure::testing::standard_kern_pairs;
using conjure::testing::test_name_record;

namespace {

    [[nodiscard]] std::vector<std::byte> kerned_font() {
        ligature_font_options options = {};
        options.outlineGlyphs = true;
        options.kernPairs = standard_kern_pairs(options);
        return make_ligature_font(options);
    }

    [[nodiscard]] bool contains(std::string_view text, std::string_view part) {
        return text.find(part) != std::string_view::npos;
    }

    // The family name the .ttf importer reads from a face whose 'name' table holds these records.
    [[nodiscard]] std::string ttf_family_name(std::vector<test_name_record> records) {
        ligature_font_options options = {};
        options.nameRecords = std::move(records);
        text_import_fixture fixture = {};
        fixture.write("assets/fonts/named.ttf", make_ligature_font(options));
        core::result<assets::import_output> imported = fixture.import(FONT_FILE_IMPORTER_ID, "fonts/named.ttf");
        REQUIRE(imported.has_value());
        const std::vector<std::byte> &payload = imported.value().assets[0].payload;
        core::result<core::json::document> facts = core::json::document::parse(
          std::string_view(reinterpret_cast<const char *>(payload.data()), payload.size())
        );
        REQUIRE(facts.has_value());
        return std::string(facts.value().root()["family"].as_string());
    }

    // The copies each mutation loop tries, and the characters and glyphs it reads back from a copy that loads.
    constexpr u32 MUTATED_COPIES = 10000;
    constexpr std::array<char32_t, 8> MUTATION_CHARACTERS = {U' ', U'-', U'.', U'0', U'a', U'x', U'~', U'\u00E9'};
    constexpr u16 MUTATION_GLYPHS_READ = 64;

    // xorshift64: the same mutations on every platform and run.
    [[nodiscard]] u64 next_random(u64 &state) noexcept {
        state ^= state << 13u;
        state ^= state >> 7u;
        state ^= state << 17u;
        return state;
    }

    /// <summary>
    /// Overwrites 1 to 8 bytes of 'bytes' with random values, at positions below 'limit' (bytes.size() at most), and
    /// cuts one copy in four short at a random length.
    /// </summary>
    void mutate(std::vector<std::byte> &bytes, usize limit, u64 &state) {
        const u64 changes = 1 + next_random(state) % 8;
        for (u64 change = 0; change < changes; ++change) {
            const usize at = static_cast<usize>(next_random(state) % limit);
            bytes[at] = static_cast<std::byte>(next_random(state));
        }
        if (next_random(state) % 4 == 0) {
            bytes.resize(static_cast<usize>(next_random(state) % bytes.size()));
        }
    }

    /// <summary>
    /// The faces the source mutation loop starts from: one kerned through a legacy 'kern' table, one through GPOS
    /// pair adjustment (formats 1 and 2, and an extension lookup).
    /// </summary>
    [[nodiscard]] std::vector<std::vector<std::byte>> mutation_faces() {
        const u16 letterA = glyph_id(ligature_glyph::LETTER_A);
        const u16 letterX = glyph_id(ligature_glyph::LETTER_X);
        const u16 period = glyph_id(ligature_glyph::PERIOD);
        conjure::testing::test_pair_classes classes = {};
        classes.coverage = {letterA, letterX};
        classes.xAdvances = {-20};
        conjure::testing::test_gsub gpos = {};
        gpos.lookups = {
            conjure::testing::test_lookup{
              .type = 2,
              .subtables = {conjure::testing::pair_format1({{letterA, letterX, -40}, {letterX, period, -15}}),
                conjure::testing::pair_format2(classes)}
            },
            conjure::testing::test_lookup{
              .type = 2,
              .subtables = {conjure::testing::pair_format1({{period, letterA, 12}})},
              .viaExtension = true
            },
        };
        gpos.featureLookups = {0, 1};
        gpos.feature = "kern";
        ligature_font_options positioned = {};
        positioned.outlineGlyphs = true;
        positioned.gpos = conjure::testing::build_gpos(gpos);
        return {kerned_font(), make_ligature_font(positioned)};
    }
}

TEST_SUITE("text/font_importer") {

    TEST_CASE("font_importer - DYNAMIC metrics equal the reader's for every cooked character, glyph and pair") {
        const std::vector<std::byte> face = kerned_font();
        core::result<opentype_font> reference = opentype_font::parse(face);
        CONJURE_REQUIRE_OK(reference);
        const opentype_font &reader = reference.value();

        text_import_fixture fixture = {};
        const font_family family = fixture.family_of(face, R"("glyphs": {"sets": ["BASIC_LATIN"]})");
        CHECK_FALSE(family.is_tofu());
        CHECK(family.mode() == font_render_mode::DYNAMIC);
        CHECK(family.units_per_em() == reader.metrics().unitsPerEm);

        std::vector<u16> glyphs = {};
        for (char32_t character = 0x20; character <= 0x7E; ++character) {
            CHECK(family.glyph_for(character) == reader.glyph_for(character));
            if (reader.glyph_for(character) != 0) {
                glyphs.push_back(reader.glyph_for(character));
            }
        }
        for (u16 glyph = 0; glyph < reader.glyph_count(); ++glyph) {
            CHECK(family.advance(glyph) == reader.advance(glyph));
        }
        CHECK(family.advance(reader.glyph_count()) == 0);
        u32 kernedPairs = 0;
        for (const u16 left : glyphs) {
            for (const u16 right : glyphs) {
                CHECK(family.kerning(left, right) == reader.kerning(left, right));
                kernedPairs += family.kerning(left, right) != 0 ? 1u : 0u;
            }
        }
        CHECK(kernedPairs == 4);
        CHECK(family.kerning(glyph_id(ligature_glyph::LETTER_A), glyph_id(ligature_glyph::LETTER_X)) == -80);

        // Line metrics come from hhea: ascender 800, descender -200, no line gap, an em of 1000.
        const line_metrics metrics = family.metrics_at(20.0f);
        CHECK(metrics.ascender == doctest::Approx(16.0f));
        CHECK(metrics.descender == doctest::Approx(-4.0f));
        CHECK(metrics.lineHeight == doctest::Approx(20.0f));

        // The program is the face, byte for byte.
        CHECK(std::vector<std::byte>(family.font_program().begin(), family.font_program().end()) == face);
        CHECK(family.subpixel_below_px() == DEFAULT_SUBPIXEL_BELOW_PX);
        CHECK(family.hinting() == font_hinting::LIGHT);
    }

    TEST_CASE("font_importer - LATIN_1 and GENERAL_PUNCTUATION resolve to their code points, missing ones skipped") {
        text_import_fixture fixture = {};
        // The default sets. The face maps ten of their 303 characters (U+0020-007E, U+00A0-00FF, U+2000-206F); the
        // other 293 draw the missing glyph without an import warning (12.1.2 counts them in `font.get`).
        const font_family family = fixture.family_of(make_ligature_font());
        CHECK(fixture.warnings.empty());
        CHECK(family.glyph_for(U'a') == glyph_id(ligature_glyph::LETTER_A));
        CHECK(family.glyph_for(U' ') == glyph_id(ligature_glyph::SPACE));
        CHECK(family.glyph_for(U'é') == 0);
        // The face maps U+0301 to its mark, but no set holds it, so it is not cooked.
        CHECK(family.glyph_for(U'́') == 0);
    }

    TEST_CASE("font_importer - a face whose kerning would take too long to read draws without it, with a warning") {
        // 400 Greek and Cyrillic glyphs and 1700 subtables, which kern no pair but the first subtable's.
        const u16 letterA = glyph_id(ligature_glyph::LETTER_A);
        const u16 letterX = glyph_id(ligature_glyph::LETTER_X);
        ligature_font_options options = {};
        options.extraGlyphs = 400;
        for (u16 extra = 0; extra < 400; ++extra) {
            options.extraCharacters.emplace_back(
              static_cast<char16_t>(0x0370 + extra),
              static_cast<u16>(glyph_id(ligature_glyph::COUNT) + extra)
            );
        }
        const auto face_of = [&](usize subtables) {
            std::vector<std::vector<std::byte>> pairs(subtables, conjure::testing::pair_format1({}));
            pairs.front() = conjure::testing::pair_format1({{letterA, letterX, -40}});
            conjure::testing::test_gsub gpos = {};
            gpos.lookups = {conjure::testing::test_lookup{.type = 2, .subtables = std::move(pairs)}};
            gpos.featureLookups = {0};
            gpos.feature = "kern";
            options.gpos = conjure::testing::build_gpos(gpos);
            return make_ligature_font(options);
        };
        constexpr std::string_view SETS = R"("glyphs": {"sets": ["BASIC_LATIN", "GREEK", "CYRILLIC"]})";
        text_import_fixture fixture = {};
        CHECK(fixture.family_of(face_of(2), SETS).kerning(letterA, letterX) == -40);
        CHECK(fixture.warnings.empty());

        const font_family family = fixture.family_of(face_of(1700), SETS);
        CHECK(family.kerning(letterA, letterX) == 0);
        CHECK(family.glyph_for(U'\u0416') != 0);
        REQUIRE(fixture.warnings.size() == 1);
        CHECK(contains(fixture.warnings[0], "faces.regular 'face.ttf' is drawn without kerning"));
        CHECK(contains(fixture.warnings[0], "1700 subtables"));
    }

    TEST_CASE("font_importer - characters of every set are cooked and kerning stops below U+3000") {
        // Three extra glyphs: U+00E9 (LATIN_1), U+2014 (GENERAL_PUNCTUATION) and U+3042 (HIRAGANA), each its own.
        ligature_font_options options = {};
        options.extraGlyphs = 3;
        const u16 eAcute = glyph_id(ligature_glyph::COUNT);
        const u16 emDash = static_cast<u16>(eAcute + 1);
        const u16 kana = static_cast<u16>(eAcute + 2);
        options.extraCharacters = {{u'\u00E9', eAcute}, {u'\u2014', emDash}, {u'\u3042', kana}};
        const u16 letterA = glyph_id(ligature_glyph::LETTER_A);
        options.kernPairs = {{letterA, eAcute, -10}, {letterA, emDash, -30}, {letterA, kana, -50}};
        const std::vector<std::byte> face = make_ligature_font(options);
        core::result<opentype_font> reference = opentype_font::parse(face);
        CONJURE_REQUIRE_OK(reference);
        REQUIRE(reference.value().kerning(letterA, kana) == -50);

        text_import_fixture fixture = {};
        const font_family family = fixture.family_of(
          face,
          R"("glyphs": {"sets": ["LATIN_1", "GENERAL_PUNCTUATION", "HIRAGANA"]})"
        );
        CHECK(family.glyph_for(U'\u00E9') == eAcute);
        CHECK(family.glyph_for(U'\u2014') == emDash);
        CHECK(family.glyph_for(U'\u3042') == kana);
        CHECK(family.kerning(letterA, eAcute) == -10);
        CHECK(family.kerning(letterA, emDash) == -30);
        CHECK(family.kerning(letterA, kana) == 0);
    }

    TEST_CASE("font_importer - GPOS pair adjustments are cooked as kerning") {
        conjure::testing::test_lookup lookup = {};
        lookup.type = 2;
        const u16 letterA = glyph_id(ligature_glyph::LETTER_A);
        const u16 letterX = glyph_id(ligature_glyph::LETTER_X);
        lookup.subtables = {conjure::testing::pair_format1({{letterA, letterX, -70}})};
        conjure::testing::test_gsub table = {};
        table.lookups = {lookup};
        table.featureLookups = {0};
        table.feature = "kern";
        ligature_font_options options = {};
        options.gpos = conjure::testing::build_gpos(table);

        text_import_fixture fixture = {};
        const font_family family = fixture.family_of(make_ligature_font(options));
        CHECK(family.kerning(letterA, letterX) == -70);
        CHECK(family.kerning(letterX, letterA) == 0);
    }

    TEST_CASE("font_file_importer - the family name is name ID 16, else 1, from the best record it can decode") {
        test_name_record macFamily = {.platform = 1, .encoding = 0, .language = 0, .nameId = 1, .text = u"Mac Name"};
        test_name_record unicodeFamily = {.platform = 0, .encoding = 3, .language = 0, .nameId = 1, .text = u"Uni"};
        // Windows (US English, then any language) before Unicode before Macintosh Roman, whatever the order.
        CHECK(ttf_family_name({macFamily, {.nameId = 1, .text = u"Win Name"}, unicodeFamily}) == "Win Name");
        CHECK(ttf_family_name({macFamily, unicodeFamily}) == "Uni");
        const test_name_record german = {.language = 0x0407, .nameId = 1, .text = u"De"};
        CHECK(ttf_family_name({german, {.nameId = 1, .text = u"Us"}}) == "Us");
        // The typographic family (16) wins over the family (1); a control character becomes a space.
        const test_name_record typographic = {.nameId = 16, .text = u"Face\x01Sans"};
        CHECK(ttf_family_name({{.nameId = 1, .text = u"Face Bold"}, typographic}) == "Face Sans");
        // Macintosh Roman keeps ASCII and marks the rest; a record of another name id is not read.
        macFamily.text = u"Caf\x8E";
        CHECK(ttf_family_name({macFamily, {.nameId = 4, .text = u"Full"}}) == "Caf?");
        CHECK(ttf_family_name({{.nameId = 4, .text = u"Full"}}).empty());
    }

    TEST_CASE("font_importer - the licence record and the family name travel in the payload") {
        text_import_fixture fixture = {};
        fixture.write("assets/fonts/OFL.txt", "SIL Open Font License\nVersion 1.1\n");
        const font_family family = fixture.family_of(
          make_ligature_font(),
          R"("name": "Test Sans", "licence": {"type": "OFL-1.1", "file": "OFL.txt", "copyright": "Copyright 2026 A")"
          R"(, "notice": "Credit"}, "glyphs": {"sets": []})"
        );
        const font_licence_record licence = family.licence();
        CHECK(licence.type == font_licence_type::OFL_1_1);
        CHECK(licence.copyright == "Copyright 2026 A");
        CHECK(licence.notice == "Credit");
        CHECK(licence.licenceText == "SIL Open Font License\nVersion 1.1\n");

        // A licence file that is missing imports with a warning and no licence text: the export decides.
        text_import_fixture missing = {};
        const font_family unlicensed = missing.family_of(
          make_ligature_font(),
          R"("licence": {"type": "OFL-1.1", "file": "OFL.txt"}, "glyphs": {"sets": []})"
        );
        REQUIRE(missing.warnings.size() == 1);
        CHECK(contains(missing.warnings[0], "licence.file 'OFL.txt'"));
        CHECK(unlicensed.licence().licenceText.empty());
        // The absent licence is still a side file, so adding it re-imports the document.
        CHECK(missing.sideFiles == std::vector<std::string>{"assets://fonts/OFL.txt", "assets://fonts/face.ttf"});
    }

    TEST_CASE("font_importer - refusals name the document and the file") {
        text_import_fixture fixture = {};
        fixture.write("assets/fonts/test.font.json", font_document_text("absent.ttf"));
        core::result<assets::import_output> missing = fixture.import(FONT_IMPORTER_ID, "fonts/test.font.json");
        CONJURE_CHECK_ERROR(missing, font_error::FONT_FACE_MISSING);
        CHECK(contains(missing.get_error().message(), "assets://fonts/test.font.json"));
        CHECK(contains(missing.get_error().message(), "absent.ttf"));

        fixture.write("assets/fonts/broken.ttf", "not a font at all");
        fixture.write("assets/fonts/test.font.json", font_document_text("broken.ttf"));
        core::result<assets::import_output> broken = fixture.import(FONT_IMPORTER_ID, "fonts/test.font.json");
        CONJURE_CHECK_ERROR(broken, font_error::FONT_FACE_INVALID);
        CHECK(contains(broken.get_error().message(), "broken.ttf"));

        fixture.write("assets/fonts/face.ttf", make_ligature_font());
        const std::vector<std::byte> notUtf8 = {std::byte{'O'}, std::byte{0xFF}, std::byte{'L'}};
        fixture.write("assets/fonts/OFL.txt", notUtf8);
        fixture.write(
          "assets/fonts/test.font.json",
          font_document_text("face.ttf", R"("licence": {"type": "OFL-1.1", "file": "OFL.txt"})")
        );
        core::result<assets::import_output> licence = fixture.import(FONT_IMPORTER_ID, "fonts/test.font.json");
        CONJURE_CHECK_ERROR(licence, font_error::FONT_LICENCE_INVALID);
        CHECK(contains(licence.get_error().message(), "OFL.txt"));

        // The document's own failures keep their codes.
        fixture.write("assets/fonts/test.font.json", font_document_text("face.ttf", R"("render": {"mode": "SDF"})"));
        core::result<assets::import_output> mode = fixture.import(FONT_IMPORTER_ID, "fonts/test.font.json");
        CONJURE_CHECK_ERROR(mode, font_error::FONT_MODE_NOT_SUPPORTED);
        CHECK(contains(mode.get_error().message(), "assets://fonts/test.font.json"));
    }

    TEST_CASE("font_importer - the import is deterministic and reads its face and licence as side files") {
        text_import_fixture fixture = {};
        fixture.write("assets/fonts/face.ttf", kerned_font());
        fixture.write("assets/fonts/OFL.txt", "licence");
        fixture.write(
          "assets/fonts/test.font.json",
          font_document_text("face.ttf", R"("licence": {"type": "OFL-1.1", "file": "OFL.txt"})")
        );
        core::result<assets::import_output> first = fixture.import(FONT_IMPORTER_ID, "fonts/test.font.json");
        core::result<assets::import_output> second = fixture.import(FONT_IMPORTER_ID, "fonts/test.font.json");
        CONJURE_REQUIRE_OK(first);
        CONJURE_REQUIRE_OK(second);
        REQUIRE(first.value().assets.size() == 1);
        const assets::imported_asset &primary = first.value().assets[0];
        CHECK(primary.payload == second.value().assets[0].payload);
        CHECK(primary.type == assets::make_asset_type_id(FONT_TYPE_NAME));
        CHECK(primary.displayName == "test");
        CHECK(primary.dependencies.empty());

        // Both are side files, so replacing the face or the licence re-imports the document.
        CHECK(fixture.sideFiles == std::vector<std::string>{"assets://fonts/OFL.txt", "assets://fonts/face.ttf"});
    }

    TEST_CASE("font_family loader - a damaged payload fails and each load gets a new identity") {
        text_import_fixture fixture = {};
        fixture.write("assets/fonts/face.ttf", make_ligature_font());
        fixture.write("assets/fonts/test.font.json", font_document_text());
        core::result<assets::import_output> imported = fixture.import(FONT_IMPORTER_ID, "fonts/test.font.json");
        CONJURE_REQUIRE_OK(imported);
        const std::vector<std::byte> &payload = imported.value().assets[0].payload;

        REQUIRE(payload.size() > 8);

        std::vector<std::byte> wrongMagic = payload;
        CONJURE_REQUIRE_NOT_NULL(wrongMagic.data()) = std::byte{'X'};
        CONJURE_CHECK_ERROR(fixture.load(wrongMagic), core::error_code::PARSE_FAILURE);
        const std::vector<std::byte> truncated(payload.begin(), payload.end() - 1);
        CONJURE_CHECK_ERROR(fixture.load(truncated), core::error_code::PARSE_FAILURE);
        std::vector<std::byte> trailing = payload;
        trailing.push_back(std::byte{0});
        CONJURE_CHECK_ERROR(fixture.load(trailing), core::error_code::PARSE_FAILURE);
        std::vector<std::byte> badMode = payload;
        (&CONJURE_REQUIRE_NOT_NULL(badMode.data()))[8] = std::byte{9};
        CONJURE_CHECK_ERROR(fixture.load(badMode), core::error_code::PARSE_FAILURE);

        core::result<font_family> first = fixture.load(payload);
        core::result<font_family> second = fixture.load(payload);
        CONJURE_REQUIRE_OK(first);
        CONJURE_REQUIRE_OK(second);
        CHECK(first.value().identity() != 0);
        CHECK(first.value().identity() != second.value().identity());
    }

    TEST_CASE("font_file_importer - a .ttf keeps its facts and a file the font check refuses fails") {
        text_import_fixture fixture = {};
        fixture.write("assets/fonts/face.ttf", kerned_font());
        core::result<assets::import_output> imported = fixture.import(FONT_FILE_IMPORTER_ID, "fonts/face.ttf");
        CONJURE_REQUIRE_OK(imported);
        REQUIRE(imported.value().assets.size() == 1);
        const assets::imported_asset &primary = imported.value().assets[0];
        CHECK(primary.type == assets::make_asset_type_id(FONT_FILE_TYPE_NAME));
        CHECK(primary.displayName == "face");

        const std::string text(reinterpret_cast<const char *>(primary.payload.data()), primary.payload.size());
        core::result<core::json::document> facts = core::json::document::parse(text);
        CONJURE_REQUIRE_OK(facts);
        CHECK(facts.value().to_canonical_string() == text);
        const core::json::value root = facts.value().root();
        CHECK(root["unitsPerEm"].as_u64() == 1000);
        CHECK(root["ascender"].as_i64() == 800);
        CHECK(root["descender"].as_i64() == -200);
        CHECK(root["kerning"].as_bool());
        CHECK(root["family"].as_string().empty());
        CHECK(root["coverage"]["BASIC_LATIN"].as_u64() == 12);
        CHECK(root["coverage"]["CJK_UNIFIED"].as_u64() == 0);

        fixture.write("assets/fonts/bad.ttf", "garbage");
        core::result<assets::import_output> bad = fixture.import(FONT_FILE_IMPORTER_ID, "fonts/bad.ttf");
        CONJURE_CHECK_ERROR(bad, font_error::FONT_FACE_INVALID);
        CHECK(contains(bad.get_error().message(), "assets://fonts/bad.ttf"));
    }

    TEST_CASE("font_licence_importer - a UTF-8 text is kept as it is and any other bytes fail") {
        text_import_fixture fixture = {};
        fixture.write("assets/fonts/LICENSE.txt", "Licence \xC3\xA9\n");
        core::result<assets::import_output> imported = fixture.import(FONT_LICENCE_IMPORTER_ID, "fonts/LICENSE.txt");
        CONJURE_REQUIRE_OK(imported);
        const assets::imported_asset &primary = imported.value().assets[0];
        CHECK(primary.type == assets::make_asset_type_id(FONT_LICENCE_TYPE_NAME));
        CHECK(primary.payload == bytes_of("Licence \xC3\xA9\n"));

        fixture.write("assets/fonts/LICENSE.txt", std::vector<std::byte>{std::byte{0xC3}});
        core::result<assets::import_output> bad = fixture.import(FONT_LICENCE_IMPORTER_ID, "fonts/LICENSE.txt");
        CONJURE_CHECK_ERROR(bad, font_error::FONT_LICENCE_INVALID);
        CHECK(contains(bad.get_error().message(), "LICENSE.txt"));
    }

    TEST_CASE("opentype_font - 10,000 mutated copies of a face parse and read back, or are refused, as the importer "
              "and the font check read them [slow]") {
        // A face is untrusted input: the importer parses it and the font check reads it. A mutated copy either loads,
        // and every read stays inside it, or is refused; the sanitizer build sees any read past it.
        const std::vector<std::vector<std::byte>> faces = mutation_faces();
        const std::array<character_range, 1> printable = {{{0x20, 0x7E}}};
        const std::array<u16, 4> kerned = {
            glyph_id(ligature_glyph::LETTER_A), glyph_id(ligature_glyph::LETTER_X), glyph_id(ligature_glyph::PERIOD),
            glyph_id(ligature_glyph::DIGIT_ZERO)
        };
        u64 state = 0x9E3779B97F4A7C15ull;
        u64 checksum = 0;
        u32 parsed = 0;
        u32 refused = 0;
        u32 checked = 0;
        for (u32 copy = 0; copy < MUTATED_COPIES; ++copy) {
            const std::vector<std::byte> &face = faces[copy % faces.size()];
            std::vector<std::byte> mutated = face;
            mutate(mutated, mutated.size(), state);
            if (check_font_data(mutated, printable).has_value()) {
                ++checked;
            }
            const core::result<face_metrics> metrics = read_face_metrics(mutated);
            checksum += metrics.has_value() ? static_cast<u64>(metrics.value().unitsPerEm) : u64{0};
            const core::result<opentype_font> font = opentype_font::parse(mutated);
            if (!font.has_value()) {
                ++refused;
                continue;
            }
            ++parsed;
            for (const char32_t character : MUTATION_CHARACTERS) {
                checksum += static_cast<u64>(font.value().glyph_for(character));
            }
            std::vector<u16> glyphs = {};
            for (u16 glyph = 0; glyph < MUTATION_GLYPHS_READ && glyph <= font.value().glyph_count(); ++glyph) {
                glyphs.push_back(glyph);
                checksum += static_cast<u64>(font.value().advance(glyph));
            }
            for (const u16 left : kerned) {
                for (const u16 right : kerned) {
                    checksum += static_cast<u64>(static_cast<u16>(font.value().kerning(left, right)));
                }
            }
            const core::result<std::vector<glyph_kerning>> pairs = font.value().kerning_pairs(glyphs);
            checksum += pairs.has_value() ? static_cast<u64>(pairs.value().size()) : u64{0};
            checksum += font.value().has_kerning() ? u64{1} : u64{0};
        }
        MESSAGE(
          "parsed " << parsed << ", refused " << refused << " and passed the font check " << checked << " of "
                    << MUTATED_COPIES << " mutated copies (checksum " << checksum << ")"
        );
        CHECK(parsed > 0);
        CHECK(refused > 0);
    }

    TEST_CASE("font_family loader - 10,000 mutated copies of a cooked payload load and read back, or are refused "
              "[slow]") {
        // A cooked payload is untrusted input to a game: its tables are decoded and read at every frame's layout.
        text_import_fixture fixture = {};
        const std::vector<std::byte> face = kerned_font();
        fixture.write("assets/fonts/face.ttf", face);
        fixture.write("assets/fonts/test.font.json", font_document_text());
        core::result<assets::import_output> imported = fixture.import(FONT_IMPORTER_ID, "fonts/test.font.json");
        CONJURE_REQUIRE_OK(imported);
        const std::vector<std::byte> payload = imported.value().assets[0].payload;
        // The font program comes last: every other copy mutates only the head and tables before it.
        REQUIRE(payload.size() > face.size());
        const usize tablesEnd = payload.size() - face.size();
        REQUIRE(std::equal(face.begin(), face.end(), payload.begin() + static_cast<std::ptrdiff_t>(tablesEnd)));

        u64 state = 0xD1B54A32D192ED03ull;
        u64 checksum = 0;
        u32 loaded = 0;
        u32 refused = 0;
        for (u32 copy = 0; copy < MUTATED_COPIES; ++copy) {
            std::vector<std::byte> mutated = payload;
            mutate(mutated, copy % 2 == 0 ? tablesEnd : mutated.size(), state);
            const core::result<font_family> family = fixture.load(mutated);
            if (!family.has_value()) {
                ++refused;
                continue;
            }
            ++loaded;
            for (const char32_t character : MUTATION_CHARACTERS) {
                const u16 glyph = family.value().glyph_for(character);
                checksum += static_cast<u64>(glyph);
                for (const char32_t next : MUTATION_CHARACTERS) {
                    const i16 kerning = family.value().kerning(glyph, family.value().glyph_for(next));
                    checksum += static_cast<u64>(static_cast<u16>(kerning));
                }
            }
            for (u16 glyph = 0; glyph < MUTATION_GLYPHS_READ; ++glyph) {
                checksum += static_cast<u64>(family.value().advance(glyph));
            }
            checksum += family.value().metrics_at(16.0f).lineHeight > 0.0f ? u64{1} : u64{0};
            checksum += static_cast<u64>(family.value().font_program().size());
            checksum += static_cast<u64>(family.value().units_per_em());
        }
        MESSAGE(
          "loaded " << loaded << " and refused " << refused << " of " << MUTATED_COPIES
                    << " mutated copies (checksum " << checksum << ")"
        );
        CHECK(loaded > 0);
        CHECK(refused > 0);
    }
}
