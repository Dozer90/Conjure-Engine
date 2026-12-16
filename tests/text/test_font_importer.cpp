#include "conjure/testing/doctest.h"
#include "conjure/testing/truetype_builder.h"
#include "text_test_support.h"

#include "conjure/text/font_document.h"
#include "conjure/text/opentype_font.h"
#include "conjure/text/register.h"
#include "conjure/text/text_layout.h"

#include "conjure/assets/asset_types.h"
#include "conjure/core/json/document.h"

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
}
