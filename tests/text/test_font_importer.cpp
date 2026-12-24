#include "conjure/testing/doctest.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/spin.h"
#include "conjure/testing/truetype_builder.h"
#include "fake_glyph_rasteriser.h"
#include "text_test_support.h"

#include "conjure/text/byte_reader.h"
#include "conjure/text/font_check.h"
#include "conjure/text/font_document.h"
#include "conjure/text/opentype_font.h"
#include "conjure/text/register.h"
#include "conjure/text/text_layout.h"

#include "conjure/assets/asset_cache.h"
#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_ref.h"
#include "conjure/assets/asset_source.h"
#include "conjure/assets/asset_type_registry.h"
#include "conjure/assets/asset_types.h"
#include "conjure/assets/assets_error.h"
#include "conjure/assets/cooked_blob.h"
#include "conjure/assets/file_watcher.h"
#include "conjure/assets/hot_reload.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/vfs/memory_file_system.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <format>
#include <initializer_list>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The font importers (docs/design/19_ui_system.md 12.1.5, 12.1.10, 12.1.14, 21.1): a font document cooks the metrics
// the reader computes (the whole character map, advances, line metrics) of each of its faces, and kerning for the
// characters of its glyph sets, its ranges and its glyph list, with the faces' programs and the licence record; a font
// file keeps its facts; a licence text is checked to be UTF-8; and each refusal names the file. A project of fonts that
// list each other as fallbacks (12.1.16): the order of a chain, a fallback that fails, a cycle, and an edited list.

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

    // A document whose "faces" object holds these members.
    [[nodiscard]] std::string faces_document_text(std::string_view faces) {
        std::string text = R"({"format": "conjure.font", "version": 1, "faces": {)";
        text += faces;
        text += "}}";
        return text;
    }

    // The family "assets/fonts/test.font.json" cooks to.
    [[nodiscard]] font_family import_family(text_import_fixture &fixture) {
        const core::result<assets::import_output> imported = fixture.import(FONT_IMPORTER_ID, "fonts/test.font.json");
        CONJURE_REQUIRE_OK(imported);
        REQUIRE(imported.value().assets.size() == 1);
        core::result<font_family> family = fixture.load(imported.value().assets[0].payload);
        CONJURE_REQUIRE_OK(family);
        return std::move(family).value();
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

    // The facts the font file importer keeps of a font.
    [[nodiscard]] core::json::document file_facts(std::span<const std::byte> font) {
        text_import_fixture fixture = {};
        fixture.write("assets/fonts/facts.ttf", font);
        const core::result<assets::import_output> imported = fixture.import(FONT_FILE_IMPORTER_ID, "fonts/facts.ttf");
        CONJURE_REQUIRE_OK(imported);
        const std::vector<std::byte> &payload = imported.value().assets[0].payload;
        core::result<core::json::document> facts = core::json::document::parse(
          std::string_view(reinterpret_cast<const char *>(payload.data()), payload.size())
        );
        CONJURE_REQUIRE_OK(facts);
        return std::move(facts).value();
    }

    // An 'OS/2' table of version 0 (78 bytes), zero but for usWeightClass, fsType and fsSelection.
    [[nodiscard]] std::vector<std::byte> os2_table(u16 weight, u16 fsType, u16 selection) {
        std::vector<std::byte> table(78);
        const auto put = [&table](usize offset, u16 value) {
            table.at(offset) = static_cast<std::byte>(static_cast<u32>(value) >> 8u);
            table.at(offset + 1) = static_cast<std::byte>(static_cast<u32>(value) & 0xFFu);
        };
        put(4, weight);
        put(8, fsType);
        put(62, selection);
        return table;
    }

    // A DYNAMIC family's payload ends with its prewarm list: here the counts of no characters and no sizes.
    constexpr usize EMPTY_PREWARM_BYTES = 8;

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

    /// <summary>
    /// A project whose fonts the asset system imports, loads and reloads, as the editor does. The faces have a
    /// character each besides the test font's own.
    /// </summary>
    class font_project {
        public:
            scoped_fake_rasteriser rasteriser;
            core::vfs::memory_file_system fileSystem = {};
            core::jobs::job_system jobs = {};
            assets::importer_registry importers = {};
            std::unique_ptr<assets::asset_manager> manager = {};
            std::unique_ptr<assets::asset_database> database = {};
            std::unique_ptr<assets::polling_file_watcher> watcher = {};
            std::unique_ptr<assets::hot_reload_controller> controller = {};

        public:
            font_project() :
                font_project(0) {}

            explicit font_project(u32 workerCount, fake_measure_gate gate = {}) :
                rasteriser(std::move(gate)) {
                core::jobs::job_system_desc jobsDesc = {};
                jobsDesc.workerCount = workerCount;
                CONJURE_REQUIRE_OK(jobs.start(jobsDesc));
                assets::asset_manager_desc desc = {};
                desc.jobs = &jobs;
                manager = std::make_unique<assets::asset_manager>(std::move(desc));
                CONJURE_REQUIRE_OK(register_asset_types(manager->types(), importers, &jobs));
                database = std::make_unique<assets::asset_database>(fileSystem, importers, manager->types(), &jobs);
                CONJURE_REQUIRE_OK(database->add_mount("assets", "assets"));
                CONJURE_REQUIRE_OK(database->open(".conjure/cache", "test"));
                manager->swap_source(std::make_unique<assets::cache_asset_source>(*database->cache(), *database));
                watcher = std::make_unique<assets::polling_file_watcher>(fileSystem, jobs, 0.0);
                controller = std::make_unique<assets::hot_reload_controller>(*database, *manager, *watcher, jobs);
                watcher->add_root("assets");
            }

            ~font_project() {
                controller.reset();
                watcher.reset();
                manager->shutdown();
                manager.reset();
                database.reset();
                jobs.stop();
            }

            font_project(const font_project &) = delete;
            font_project &operator=(const font_project &) = delete;

        public:
            /// <summary>
            /// Writes "assets/<name>.font.json", whose face has 'character', with these document members.
            /// </summary>
            void write_font(std::string_view name, char16_t character, std::string_view members = {}) {
                ligature_font_options options = {};
                options.extraGlyphs = 1;
                options.extraCharacters = {{character, glyph_id(ligature_glyph::COUNT)}};
                const std::string face = std::string(name) + ".ttf";
                CONJURE_REQUIRE_OK(fileSystem.write_file("assets/" + face, make_ligature_font(options)));
                write_document(name, members);
            }

            void write_document(std::string_view name, std::string_view members) {
                const std::string text = font_document_text(std::string(name) + ".ttf", members);
                CONJURE_REQUIRE_OK(fileSystem.write_file("assets/" + std::string(name) + ".font.json", bytes_of(text)));
            }

            /// <summary>
            /// Scans, imports what is stale, and takes that as what the watcher has seen.
            /// </summary>
            [[nodiscard]] assets::import_report import_all() {
                CONJURE_REQUIRE_OK(database->scan());
                const core::result<assets::import_report> report = database->import_stale(jobs);
                CONJURE_REQUIRE_OK(report);
                CONJURE_REQUIRE_OK(watcher->snapshot());
                return report.value();
            }

            /// <summary>
            /// Imports and reloads what changed since: two passes of the watcher, which waits for a file to settle.
            /// </summary>
            void reload_changes() {
                CONJURE_REQUIRE_OK(watcher->scan_now());
                CONJURE_REQUIRE_OK(watcher->scan_now());
                controller->update();
                manager->flush();
            }

            [[nodiscard]] assets::asset_id id_of(std::string_view name) const {
                const std::optional<assets::asset_id> id =
                  database->find_by_path("assets://" + std::string(name) + ".font.json");
                REQUIRE(id.has_value());
                return *id;
            }

            [[nodiscard]] assets::asset_handle load(std::string_view name) {
                assets::asset_handle handle = manager->load(id_of(name));
                manager->flush();
                return handle;
            }
    };

    // "fallback" with these documents of the project, in order.
    [[nodiscard]] std::string fallback_member(std::initializer_list<std::string_view> names) {
        std::string text = {};
        for (const std::string_view name : names) {
            text += text.empty() ? "\"fallback\": [" : ", ";
            text += "\"assets://" + std::string(name) + ".font.json\"";
        }
        return text + "]";
    }

    // The names of the families of a loaded font's chain, comma-separated.
    [[nodiscard]] std::string chain_names(const assets::asset_handle &handle) {
        const font_family &family = CONJURE_REQUIRE_NOT_NULL(handle.get<font_family>());
        std::string names = {};
        for (usize index = 0; index < family.chain_size(); ++index) {
            names += index == 0 ? "" : ",";
            names += CONJURE_REQUIRE_NOT_NULL(family.chain_family(index).data().get()).head.familyName;
        }
        return names;
    }
}

TEST_SUITE("text/font_importer") {

    TEST_CASE("font_importer - DYNAMIC metrics equal the reader's for every listed character, glyph and pair") {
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
        // No set holds U+0301, and a DYNAMIC family draws it all the same: the face maps it to its mark.
        CHECK(family.glyph_for(U'\u0301') == glyph_id(ligature_glyph::MARK));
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
        CHECK(missing.sideFiles == std::vector<std::string>{
          "assets://fonts/OFL.txt", "assets://fonts/face.ttf", "assets://fonts/test.glyphs.json"});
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
        fixture.write("assets/fonts/test.font.json", font_document_text("face.ttf", R"("render": {"mode": "MSDF"})"));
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

        // Both are side files, so replacing the face or the licence re-imports the document; so is the glyph list,
        // which this document does not have yet.
        CHECK(fixture.sideFiles == std::vector<std::string>{
          "assets://fonts/OFL.txt", "assets://fonts/face.ttf", "assets://fonts/test.glyphs.json"});
        CHECK(fixture.warnings.empty());
    }

    TEST_CASE("font_importer - every face a document names is cooked with its own tables and program") {
        const u16 letterA = glyph_id(ligature_glyph::LETTER_A);
        const u16 letterX = glyph_id(ligature_glyph::LETTER_X);
        // Four faces no two of which are alike: each kerns "ax" by its own amount, and only the bold one maps U+00E9.
        const auto kerned_by = [&](i16 amount, bool accented) {
            ligature_font_options options = {};
            options.kernPairs = {{letterA, letterX, amount}};
            if (accented) {
                options.extraGlyphs = 1;
                options.extraCharacters = {{u'\u00E9', glyph_id(ligature_glyph::COUNT)}};
            }
            return make_ligature_font(options);
        };
        const std::vector<std::byte> bold = kerned_by(-20, true);
        const std::vector<std::byte> italic = kerned_by(-30, false);
        const std::vector<std::byte> boldItalic = kerned_by(-40, false);
        text_import_fixture fixture = {};
        fixture.write("assets/fonts/face.ttf", kerned_by(-10, false));
        fixture.write("assets/fonts/b.ttf", bold);
        fixture.write("assets/fonts/i.ttf", italic);
        fixture.write("assets/fonts/bi.ttf", boldItalic);
        fixture.write(
          "assets/fonts/test.font.json",
          faces_document_text(R"("regular": "face.ttf", "bold": "b.ttf", "italic": "i.ttf", "boldItalic": "bi.ttf")")
        );
        const font_family family = import_family(fixture);
        CHECK(fixture.warnings.empty());

        CHECK(family.has_face(font_face_style::REGULAR));
        CHECK(family.has_face(font_face_style::BOLD));
        CHECK(family.has_face(font_face_style::ITALIC));
        CHECK(family.has_face(font_face_style::BOLD_ITALIC));
        CHECK_FALSE(family.has_face(font_face_style::COUNT));
        CHECK(family.kerning(letterA, letterX) == -10);
        CHECK(family.kerning(letterA, letterX, font_face_style::BOLD) == -20);
        CHECK(family.kerning(letterA, letterX, font_face_style::ITALIC) == -30);
        CHECK(family.kerning(letterA, letterX, font_face_style::BOLD_ITALIC) == -40);
        CHECK(family.glyph_for(U'\u00E9') == 0);
        CHECK(family.glyph_for(U'\u00E9', font_face_style::BOLD) == glyph_id(ligature_glyph::COUNT));
        CHECK(family.advance(glyph_id(ligature_glyph::COUNT)) == 0);
        CHECK(family.advance(glyph_id(ligature_glyph::COUNT), font_face_style::BOLD) != 0);
        CHECK(family.units_per_em(font_face_style::ITALIC) == 1000);
        CHECK(std::ranges::equal(family.font_program(font_face_style::BOLD), bold));
        CHECK(std::ranges::equal(family.font_program(font_face_style::ITALIC), italic));
        CHECK(std::ranges::equal(family.font_program(font_face_style::BOLD_ITALIC), boldItalic));

        // Each face is a side file, so replacing one re-imports the family.
        CHECK(fixture.sideFiles == std::vector<std::string>{"assets://fonts/b.ttf", "assets://fonts/bi.ttf",
          "assets://fonts/face.ttf", "assets://fonts/i.ttf", "assets://fonts/test.glyphs.json"});
    }

    TEST_CASE("font_importer - a named face that is missing warns and its style draws with the regular face") {
        text_import_fixture fixture = {};
        const std::vector<std::byte> regular = kerned_font();
        fixture.write("assets/fonts/face.ttf", regular);
        fixture.write(
          "assets/fonts/test.font.json",
          faces_document_text(R"("regular": "face.ttf", "bold": "absent.ttf")")
        );
        const font_family family = import_family(fixture);
        REQUIRE(fixture.warnings.size() == 1);
        CHECK(contains(fixture.warnings[0], "faces.bold 'absent.ttf'"));
        CHECK(contains(fixture.warnings[0], "regular face"));
        CHECK_FALSE(family.has_face(font_face_style::BOLD));
        CHECK(family.glyph_for(U'a', font_face_style::BOLD) == glyph_id(ligature_glyph::LETTER_A));
        CHECK(std::ranges::equal(family.font_program(font_face_style::BOLD), regular));
        // Its path is watched, so the file's arrival re-imports the family.
        CHECK(std::ranges::find(fixture.sideFiles, "assets://fonts/absent.ttf") != fixture.sideFiles.end());

        // A style the document does not name has nothing missing to warn about.
        fixture.write("assets/fonts/test.font.json", faces_document_text(R"("regular": "face.ttf")"));
        CHECK_FALSE(import_family(fixture).has_face(font_face_style::BOLD));
        CHECK(fixture.warnings.empty());

        // A face that is there and is no font fails the import, as the regular one does.
        fixture.write("assets/fonts/absent.ttf", "not a font at all");
        fixture.write(
          "assets/fonts/test.font.json",
          faces_document_text(R"("regular": "face.ttf", "bold": "absent.ttf")")
        );
        const core::result<assets::import_output> broken = fixture.import(FONT_IMPORTER_ID, "fonts/test.font.json");
        CONJURE_CHECK_ERROR(broken, font_error::FONT_FACE_INVALID);
        CHECK(contains(broken.get_error().message(), "faces.bold 'absent.ttf'"));
    }

    TEST_CASE("font_importer - a variable font warns that only its default instance is drawn") {
        ligature_font_options options = {};
        options.extraTables = {{"fvar", std::vector<std::byte>(16)}};
        text_import_fixture fixture = {};
        CHECK_FALSE(fixture.family_of(make_ligature_font(options)).is_tofu());
        REQUIRE(fixture.warnings.size() == 1);
        CHECK(contains(fixture.warnings[0], "faces.regular 'face.ttf' is a variable font"));
    }

    TEST_CASE("font_importer - a DYNAMIC family draws all its face has, and the listed characters kern") {
        // Three characters outside the default sets: one the ranges name, one the list, one neither.
        ligature_font_options options = {};
        options.extraGlyphs = 3;
        const u16 letterA = glyph_id(ligature_glyph::LETTER_A);
        const u16 ranged = glyph_id(ligature_glyph::COUNT);
        const u16 listed = static_cast<u16>(ranged + 1);
        const u16 unlisted = static_cast<u16>(ranged + 2);
        options.extraCharacters = {{u'\u0416', ranged}, {u'\u0E01', listed}, {u'\u1E00', unlisted}};
        options.kernPairs = {{letterA, ranged, -10}, {letterA, listed, -20}, {letterA, unlisted, -30}};
        const std::vector<std::byte> face = make_ligature_font(options);
        constexpr std::string_view LIST = R"({"format": "conjure.font_glyphs", "version": 1, )"
                                          R"("characters": [97, 3585, 3586], "sizesPx": [16], "outlinesPx": []})";

        text_import_fixture fixture = {};
        fixture.write("assets/fonts/test.glyphs.json", LIST);
        const font_family family = fixture.family_of(face, R"("glyphs": {"ranges": [[1024, 1279], [1040, 1050]]})");
        CHECK(fixture.warnings.empty());
        CHECK(family.glyph_for(U'a') == letterA);
        CHECK(family.glyph_for(U'\u0416') == ranged);
        CHECK(family.glyph_for(U'\u0E01') == listed);
        CHECK(family.glyph_for(U'\u1E00') == unlisted);
        CHECK(family.glyph_for(U'\u1E01') == 0);
        CHECK(family.kerning(letterA, ranged) == -10);
        CHECK(family.kerning(letterA, listed) == -20);
        CHECK(family.kerning(letterA, unlisted) == 0);

        // The list is what a DYNAMIC family may be prewarmed with, for a document that asks for it: the characters
        // its face has (this one lacks U+0E02).
        CHECK(family.prewarm_characters().empty());
        CHECK(family.prewarm_sizes().empty());
        const font_family prewarmed = fixture.family_of(face, R"("render": {"dynamic": {"prewarm": "CLOSURE"}})");
        CHECK(std::ranges::equal(prewarmed.prewarm_characters(), std::vector<char32_t>{U'a', U'\u0E01'}));
        CHECK(std::ranges::equal(prewarmed.prewarm_sizes(), std::vector<f32>{16.0f}));
        const auto refused = [&prewarmed](auto &&change) {
            detail::font_family_data bad = *prewarmed.data();
            change(bad);
            CONJURE_CHECK_ERROR(
              detail::decode_font_family(detail::encode_font_family(bad)),
              core::error_code::PARSE_FAILURE
            );
        };
        refused([](detail::font_family_data &bad) { bad.prewarmCharacters = {U'a', U' '}; });
        refused([](detail::font_family_data &bad) { bad.prewarmCharacters = {U'a', U'b'}; });
        refused([](detail::font_family_data &bad) { bad.prewarmCharacters = {static_cast<char32_t>(0x110000)}; });
        refused([](detail::font_family_data &bad) { bad.prewarmSizesPx = {0.0f}; });
        refused([](detail::font_family_data &bad) { bad.prewarmSizesPx = {16.0f, 16.0f}; });
        refused([](detail::font_family_data &bad) { bad.prewarmSizesPx = {std::numeric_limits<f32>::quiet_NaN()}; });
        refused([](detail::font_family_data &bad) { bad.prewarmSizesPx = {5000.0f}; });
        refused([](detail::font_family_data &bad) {
            bad.prewarmSizesPx.clear();
            for (usize size = 1; size <= MAX_FONT_SIZE_COUNT + 1; ++size) {
                bad.prewarmSizesPx.push_back(static_cast<f32>(size));
            }
        });

        // A document that opts out neither reads the list nor watches it.
        const font_family closed = fixture.family_of(face, R"("glyphs": {"closure": false})");
        CHECK(closed.glyph_for(U'\u0E01') == listed);
        CHECK(closed.kerning(letterA, listed) == 0);
        CHECK(fixture.sideFiles == std::vector<std::string>{"assets://fonts/face.ttf"});

        // A list that is there and cannot be read (here a folder has its name) is a warning, unlike a missing one.
        text_import_fixture unreadable = {};
        REQUIRE(unreadable.fileSystem.create_directories("assets/fonts/test.glyphs.json").has_value());
        CHECK(unreadable.family_of(face, R"("glyphs": {"ranges": [[1024, 1279]]})").kerning(letterA, ranged) == -10);
        REQUIRE(unreadable.warnings.size() == 1);
        CHECK(contains(unreadable.warnings[0], "the glyph list 'test.glyphs.json' cannot be read"));

        // A list that is not one fails the import, naming its file and line.
        fixture.write("assets/fonts/test.glyphs.json", "{\n<<<<<<< ours\n}");
        fixture.write("assets/fonts/test.font.json", font_document_text());
        const core::result<assets::import_output> broken = fixture.import(FONT_IMPORTER_ID, "fonts/test.font.json");
        CONJURE_CHECK_ERROR(broken, font_error::FONT_JSON_INVALID);
        CHECK(contains(broken.get_error().message(), "assets://fonts/test.glyphs.json:2: "));
    }

    TEST_CASE("font_importer - code points no text can hold are neither checked nor cooked") {
        // Glyphs for a surrogate, a private use character, the replacement character and U+FFFE, and a closing segment
        // whose idDelta of 0 maps U+FFFF to glyph 65535, as some fonts have it.
        ligature_font_options options = {};
        options.extraGlyphs = 4;
        const u16 first = glyph_id(ligature_glyph::COUNT);
        options.extraCharacters = {
            {static_cast<char16_t>(0xD800), first},
            {u'\uE000', static_cast<u16>(first + 1)},
            {u'\uFFFD', static_cast<u16>(first + 2)},
            {static_cast<char16_t>(0xFFFE), static_cast<u16>(first + 3)},
        };
        std::vector<std::byte> face = make_ligature_font(options);
        const core::result<opentype_font> parsed = opentype_font::parse(face, character_map_rule::OPENTYPE);
        CONJURE_REQUIRE_OK(parsed);
        const std::span<const std::byte> cmap = parsed.value().table(opentype_tag("cmap"));
        // The format 4 subtable starts 12 bytes in: 14 bytes, the end codes, 2 bytes, the start codes, the deltas.
        const usize segments = static_cast<usize>(read_u16(cmap, 12 + 6)) / 2;
        const usize closingDelta = 12 + 16 + segments * 4 + (segments - 1) * 2;
        REQUIRE(read_u16(cmap, closingDelta) == 1);
        const usize place = static_cast<usize>(cmap.data() - parsed.value().data().data()) + closingDelta;
        constexpr std::array<character_range, 2> CLOSING = {{{0x20, 0x7E}, {0xFFFF, 0xFFFF}}};
        REQUIRE(check_font_data(face, CLOSING).has_value());
        face.at(place + 1) = std::byte{0};
        REQUIRE_FALSE(check_font_data(face, CLOSING).has_value());

        text_import_fixture fixture = {};
        const font_family family = fixture.family_of(face, R"("glyphs": {"ranges": [[0, 1114111]]})");
        CHECK(fixture.warnings.empty());
        CHECK(family.glyph_for(static_cast<char32_t>(0xD800)) == 0);
        CHECK(family.glyph_for(U'\uE000') == first + 1);
        CHECK(family.glyph_for(U'\uFFFD') == first + 2);
        CHECK(family.glyph_for(static_cast<char32_t>(0xFFFE)) == 0);
        CHECK(family.glyph_for(static_cast<char32_t>(0xFFFF)) == 0);
    }

    TEST_CASE("font importers - a character map is read as OpenType defines it, not as the editor's rasteriser does") {
        // Search fields of 0 leave stb_truetype on the first segment, and it adds no idDelta to the glyph of '='.
        ligature_font_options options = {};
        const font_family expected = text_import_fixture().family_of(make_ligature_font(options));
        options.zeroSearchFields = true;
        const std::vector<std::byte> searched = make_ligature_font(options);
        text_import_fixture fixture = {};
        const font_family family = fixture.family_of(searched);
        CHECK(fixture.warnings.empty());
        for (const char32_t character : MUTATION_CHARACTERS) {
            CHECK(family.glyph_for(character) == expected.glyph_for(character));
        }
        CHECK(file_facts(searched).root()["coverage"]["BASIC_LATIN"].as_u64() == 10);
        options.zeroSearchFields = false;
        options.equalGlyphArrayDelta = 5;
        const font_family shifted = fixture.family_of(make_ligature_font(options));
        CHECK(shifted.glyph_for(U'=') == glyph_id(ligature_glyph::EQUAL) + 5);
        CHECK(shifted.glyph_for(U'-') == glyph_id(ligature_glyph::HYPHEN));
    }

    TEST_CASE("font_importer - kerning is cooked between 1024 glyphs at most, those of the glyph sets first") {
        // The sets that are kerned fit together, whatever else a document lists.
        usize setCharacters = 0;
        for (usize set = 0; set < static_cast<usize>(font_glyph_set::COUNT); ++set) {
            for (const code_point_range &range : glyph_set_ranges(static_cast<font_glyph_set>(set))) {
                setCharacters += range.first < 0x3000 ? static_cast<usize>(range.last - range.first) + 1 : 0;
            }
        }
        CHECK(setCharacters <= 1024);

        // A small font that kerns every glyph with every other through one class pair: 3000 characters from U+1000 on,
        // and the em dash, which stands after them and is in a default set.
        constexpr u16 EXTRA = 3000;
        const u16 letterA = glyph_id(ligature_glyph::LETTER_A);
        const u16 first = glyph_id(ligature_glyph::COUNT);
        const u16 emDash = static_cast<u16>(first + EXTRA);
        ligature_font_options options = {};
        options.extraGlyphs = EXTRA + 1;
        for (u16 extra = 0; extra < EXTRA; ++extra) {
            options.extraCharacters.emplace_back(
              static_cast<char16_t>(0x1000 + extra),
              static_cast<u16>(first + extra)
            );
        }
        options.extraCharacters.emplace_back(u'\u2014', emDash);
        conjure::testing::test_pair_classes classes = {};
        for (u16 glyph = 1; glyph <= emDash; ++glyph) {
            classes.coverage.push_back(glyph);
        }
        classes.xAdvances = {-10};
        conjure::testing::test_gsub gpos = {};
        gpos.lookups = {
            conjure::testing::test_lookup{.type = 2, .subtables = {conjure::testing::pair_format2(classes)}}
        };
        gpos.featureLookups = {0};
        gpos.feature = "kern";
        options.gpos = conjure::testing::build_gpos(gpos);

        text_import_fixture fixture = {};
        const font_family family = fixture.family_of(
          make_ligature_font(options),
          R"("glyphs": {"ranges": [[0, 12287]]})"
        );
        // The default sets hold ten of the named characters and the em dash; the ranges add U+0301, then the extra ones
        // in order. That leaves room for 1012 of the 3000.
        CHECK(family.kerning(letterA, emDash) == -10);
        CHECK(family.kerning(emDash, letterA) == -10);
        CHECK(family.kerning(letterA, glyph_id(ligature_glyph::MARK)) == -10);
        CHECK(family.kerning(letterA, static_cast<u16>(first + 1011)) == -10);
        CHECK(family.kerning(letterA, static_cast<u16>(first + 1012)) == 0);
        CHECK(family.glyph_for(static_cast<char32_t>(0x1000 + EXTRA - 1)) == first + EXTRA - 1);
        REQUIRE(fixture.warnings.size() == 1);
        CHECK(contains(fixture.warnings[0], "faces.regular 'face.ttf' is kerned between 1024 glyphs at most"));
        CHECK(contains(fixture.warnings[0], "1988 more"));
    }

    TEST_CASE("font_importer - a changed glyph list re-imports the family through the asset database") {
        const u16 letterA = glyph_id(ligature_glyph::LETTER_A);
        ligature_font_options options = {};
        options.extraGlyphs = 1;
        options.extraCharacters = {{u'\u0416', glyph_id(ligature_glyph::COUNT)}};
        options.kernPairs = {{letterA, glyph_id(ligature_glyph::COUNT), -25}};
        text_import_fixture fixture = {};
        fixture.write("assets/fonts/face.ttf", make_ligature_font(options));
        fixture.write("assets/fonts/test.font.json", font_document_text());
        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc jobsDesc = {};
        jobsDesc.workerCount = 0;
        CONJURE_REQUIRE_OK(jobs.start(jobsDesc));
        {
            assets::asset_database database(fixture.fileSystem, fixture.importers, fixture.types, &jobs);
            CONJURE_REQUIRE_OK(database.add_mount("assets", "assets"));
            CONJURE_REQUIRE_OK(database.open(".conjure/cache", "test"));
            // Scans, imports what is stale and gives the kerning the cooked family then has before the character, which
            // it has while the list names it.
            const auto cooked_kerning = [&]() -> i16 {
                CONJURE_REQUIRE_OK(database.scan());
                const core::result<assets::import_report> report = database.import_stale(jobs);
                CONJURE_REQUIRE_OK(report);
                CHECK(report.value().failures.empty());
                const std::optional<assets::asset_id> id = database.find_by_path("assets://fonts/test.font.json");
                REQUIRE(id.has_value());
                const core::result<assets::cooked_blob> blob =
                  CONJURE_REQUIRE_NOT_NULL(database.cache()).read(*id);
                CONJURE_REQUIRE_OK(blob);
                const core::result<font_family> family = fixture.load(blob.value().payload);
                CONJURE_REQUIRE_OK(family);
                return family.value().kerning(letterA, family.value().glyph_for(U'\u0416'));
            };
            CHECK(cooked_kerning() == 0);
            const auto write_list = [&](std::string_view characters) {
                std::string text = R"({"format": "conjure.font_glyphs", "version": 1, "characters": [)";
                text += characters;
                text += "]}";
                fixture.write("assets/fonts/test.glyphs.json", text);
            };
            // The list's first appearance, its change and its removal each reach the family.
            write_list("1046");
            CHECK(cooked_kerning() == -25);
            write_list("1048");
            CHECK(cooked_kerning() == 0);
            write_list("1046, 1048");
            CHECK(cooked_kerning() == -25);
            CONJURE_REQUIRE_OK(fixture.fileSystem.remove("assets/fonts/test.glyphs.json"));
            CHECK(cooked_kerning() == 0);
        }
        jobs.stop();
    }

    TEST_CASE("font fallbacks - a chain is depth first with each family once, and the family's own characters first") {
        font_project project = {};
        project.write_font("a", u'\u0410', fallback_member({"b", "c"}));
        project.write_font("b", u'\u0411', fallback_member({"d"}));
        project.write_font("c", u'\u0412', fallback_member({"d", "e"}));
        project.write_font("d", u'\u0413');
        project.write_font("e", u'\u0414');
        CHECK(project.import_all().failures.empty());

        const assets::asset_handle a = project.load("a");
        CHECK(chain_names(a) == "a,b,d,c,e");
        const font_family &family = CONJURE_REQUIRE_NOT_NULL(a.get<font_family>());
        CHECK(family.document() == project.id_of("a"));
        CHECK(family.chain_family(2).document() == project.id_of("d"));
        CHECK(family.find_in_chain(U'a').family == 0);
        CHECK(family.find_in_chain(U'\u0410').family == 0);
        CHECK(family.find_in_chain(U'\u0411').family == 1);
        CHECK(family.find_in_chain(U'\u0413').family == 2);
        CHECK(family.find_in_chain(U'\u0412').family == 3);
        CHECK(family.find_in_chain(U'\u0414').family == 4);
        CHECK(family.find_in_chain(U'\u0415').glyph == 0);
        CHECK(chain_names(project.load("c")) == "c,d,e");
    }

    TEST_CASE("font fallbacks - an edited list, of the font or of a fallback, changes the chain without importing the "
              "fonts that list it") {
        font_project project = {};
        project.write_font("a", u'\u0410', fallback_member({"b"}));
        project.write_font("b", u'\u0411');
        project.write_font("c", u'\u0412');
        CHECK(project.import_all().failures.empty());
        const assets::asset_handle a = project.load("a");
        const assets::asset_handle b = project.load("b");
        REQUIRE(chain_names(a) == "a,b");
        const u64 before = CONJURE_REQUIRE_NOT_NULL(a.get<font_family>()).identity();
        CHECK(CONJURE_REQUIRE_NOT_NULL(a.get<font_family>()).find_in_chain(U'\u0412').glyph == 0);

        project.write_document("b", fallback_member({"c"}));
        project.reload_changes();
        CHECK(project.controller->last_report().sourcesReimported == 1);
        CHECK(chain_names(b) == "b,c");
        CHECK(chain_names(a) == "a,b,c");
        // A new identity, so no run or measured label laid out before is reused.
        const font_family &reloaded = CONJURE_REQUIRE_NOT_NULL(a.get<font_family>());
        CHECK(reloaded.identity() != before);
        CHECK(reloaded.find_in_chain(U'\u0412').family == 2);
        CHECK(reloaded.chain_family(1).identity() == CONJURE_REQUIRE_NOT_NULL(b.get<font_family>()).identity());

        project.write_document("a", fallback_member({"c", "b"}));
        project.reload_changes();
        CHECK(chain_names(a) == "a,c,b");
    }

    TEST_CASE("font fallbacks - a RASTER font draws a character outside its bake with its DYNAMIC fallback") {
        font_project project = {};
        const std::string raster = R"("render": {"mode": "RASTER", "raster": {"sizes": [20], "scales": [1]}}, )";
        // Both faces have the character, and the RASTER font's glyph sets do not name it.
        project.write_font("pixel", u'\u0416', raster + fallback_member({"names"}));
        project.write_font("names", u'\u0416');
        CHECK(project.import_all().failures.empty());
        const assets::asset_handle pixel = project.load("pixel");
        const font_family &family = CONJURE_REQUIRE_NOT_NULL(pixel.get<font_family>());
        REQUIRE(family.mode() == font_render_mode::RASTER);
        CHECK(family.find_in_chain(U'a').family == 0);
        const font_chain_glyph found = family.find_in_chain(U'\u0416');
        CHECK(found.family == 1);
        CHECK(found.glyph != 0);
        CHECK(family.chain_family(1).mode() == font_render_mode::DYNAMIC);
    }

    TEST_CASE("font fallbacks - a font that does not load is left out of the chains, and those still load") {
        font_project project = {};
        project.write_font("a", u'\u0410', fallback_member({"broken", "c"}));
        project.write_font("broken", u'\u0411');
        project.write_font("c", u'\u0412');
        CONJURE_REQUIRE_OK(project.fileSystem.write_file("assets/broken.ttf", bytes_of("not a font")));
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        CHECK_FALSE(project.import_all().failures.empty());
        const assets::asset_handle a = project.load("a");
        REQUIRE(a.state() == assets::asset_state::LOADED);
        CHECK(chain_names(a) == "a,c");
        CHECK(logs.count(core::log_level::ERR) > 0);
    }

    TEST_CASE("font fallbacks - fonts that list each other are refused at the import and at the load") {
        font_project project = {};
        project.write_font("a", u'\u0410', fallback_member({"b"}));
        project.write_font("b", u'\u0411', fallback_member({"a"}));
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        static_cast<void>(project.import_all());
        for (const std::string_view name : {"a", "b"}) {
            CAPTURE(name);
            const std::optional<assets::asset_record> record = project.database->find(project.id_of(name));
            REQUIRE(record.has_value());
            CHECK(record->status == assets::asset_record_status::CYCLIC_DEPENDENCY);
            CHECK(logs.contains(core::log_level::WARN, project.id_of(name).to_string()));
            const assets::asset_handle handle = project.load(name);
            CHECK(handle.state() == assets::asset_state::FAILED);
            CHECK(
              CONJURE_REQUIRE_NOT_NULL(project.manager->last_error(project.id_of(name)))
                .is(assets::assets_error::CYCLIC_DEPENDENCY)
            );
        }
    }

    TEST_CASE("font fallbacks - the warning about fonts that list each other names the files of the loop in order") {
        font_project project = {};
        std::vector<std::string_view> names = {};
        SUBCASE("two fonts") {
            names = {"latin", "japanese"};
        }
        SUBCASE("three fonts") {
            names = {"latin", "japanese", "arabic"};
        }
        for (usize index = 0; index < names.size(); ++index) {
            const std::string_view next = names[(index + 1) % names.size()];
            project.write_font(names[index], static_cast<char16_t>(u'\u0410' + index), fallback_member({next}));
        }
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        static_cast<void>(project.import_all());

        const std::vector<std::string> warnings = logs.messages(core::log_level::WARN);
        for (usize index = 0; index < names.size(); ++index) {
            const std::string file = std::format("'assets://{}.font.json'", names[index]);
            std::string loop = file;
            for (usize step = 1; step <= names.size(); ++step) {
                loop += std::format(" -> 'assets://{}.font.json'", names[(index + step) % names.size()]);
            }
            const std::string expected = std::format(
              "{} (asset {}) is part of a dependency cycle, so it can never load: {}. Take one asset of the loop out "
              "of the list that names it, such as a font's 'fallback'",
              file,
              project.id_of(names[index]),
              loop
            );
            CAPTURE(expected);
            CHECK(std::count(warnings.begin(), warnings.end(), expected) == 1);
        }
    }

    TEST_CASE("font fallbacks - a list names documents of the project, and a path with none warns") {
        font_project project = {};
        project.write_font("a", u'\u0410', fallback_member({"gone", "b"}));
        project.write_font("b", u'\u0411');
        const assets::import_report report = project.import_all();
        CHECK(report.failures.empty());
        REQUIRE(report.warnings.size() == 1);
        CHECK(contains(report.warnings.front(), "assets://gone.font.json"));
        CHECK(chain_names(project.load("a")) == "a,b");
    }

    TEST_CASE("font fallbacks - a document that appears where a list named none joins the chain, and the export is no "
              "longer refused for it") {
        font_project project = {};
        project.write_font("a", u'\u0410', R"("licence": {"type": "CC0-1.0"}, )" + fallback_member({"late", "b"}));
        project.write_font("b", u'\u0411');
        CHECK(project.import_all().failures.empty());
        const assets::asset_handle a = project.load("a");
        REQUIRE(chain_names(a) == "a,b");
        const auto refusal = [&project]() {
            const assets::asset_type_desc &type =
              CONJURE_REQUIRE_NOT_NULL(project.manager->types().find(FONT_TYPE_NAME));
            const core::result<assets::cooked_blob> blob = project.database->cache()->read(project.id_of("a"));
            CONJURE_REQUIRE_OK(blob);
            return type.exportInspector(blob.value(), "assets://a.font.json").refusal;
        };
        CHECK(contains(refusal(), "assets://late.font.json"));

        project.write_font("late", u'\u0412');
        project.reload_changes();
        CHECK(chain_names(a) == "a,late,b");
        CHECK(CONJURE_REQUIRE_NOT_NULL(a.get<font_family>()).find_in_chain(U'\u0412').family == 1);
        CHECK(refusal().empty());

        // The document is a dependency from here on: an edit of it no longer imports the font.
        project.write_document("late", R"("name": "Later")");
        project.reload_changes();
        CHECK(project.controller->last_report().sourcesReimported == 1);
        CHECK(chain_names(a) == "a,Later,b");
    }

    TEST_CASE("font fallbacks - a start that puts its imports off loads a font with the fallback that appeared since") {
        font_project project = {};
        project.write_font("a", u'\u0410', fallback_member({"late", "b"}));
        project.write_font("b", u'\u0411');
        CHECK(project.import_all().failures.empty());
        // A path with no document yet does not make every start import the font again.
        CONJURE_REQUIRE_OK(project.database->scan());
        CHECK(project.database->stale_ids().empty());

        // The document is added while the project is closed, and the next start lists the imports for later.
        project.write_font("late", u'\u0412');
        CONJURE_REQUIRE_OK(project.database->scan());
        project.database->defer_stale_imports();
        CHECK(project.database->is_import_deferred(project.id_of("a")));
        CHECK(project.database->is_import_deferred(project.id_of("late")));
        CHECK_FALSE(project.database->is_import_deferred(project.id_of("b")));
        project.manager->set_load_hook([&project](std::span<const assets::asset_id> ids) {
            CHECK(project.database->import_deferred_for(ids, project.jobs).has_value());
        });

        const conjure::testing::log_capture logs = {};
        const assets::asset_handle a = project.load("a");
        REQUIRE(a.state() == assets::asset_state::LOADED);
        CHECK(chain_names(a) == "a,late,b");
        CHECK_FALSE(project.database->is_import_deferred(project.id_of("late")));
        CHECK(logs.count(core::log_level::WARN) == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("font_importer - one baked document that is imported alone is baked on the job system [parallel]") {
        // The first glyph waits until a second thread has a context, which only the job system can bring.
        std::atomic<u32> contexts = 0;
        std::atomic<bool> timedOut = false;
        font_project project(4, [&](const fake_rasteriser_counters &counts) {
            if (!timedOut.load() &&
                !conjure::testing::spin_until_polls([&] { return counts.contextsCreated.load() >= contexts.load(); })) {
                timedOut.store(true);
            }
            return !timedOut.load();
        });
        constexpr std::string_view MEMBERS =
          R"("render": {"mode": "RASTER", "raster": {"sizes": [10, 20, 30, 40], "scales": [1, 1.5]}})";
        project.write_font("a", u'\u0410', MEMBERS);
        CHECK(project.import_all().failures.empty());

        contexts.store(project.rasteriser.counters().contextsCreated.load() + 2);
        project.write_document("a", std::string(MEMBERS) + R"(, "name": "Edited")");
        project.reload_changes();
        CHECK(project.controller->last_report().sourcesReimported == 1);
        CHECK_FALSE(timedOut.load());
        CHECK(project.rasteriser.counters().concurrentUses.load() == 0);
    }

    TEST_CASE("font_family loader - without a rasteriser a DYNAMIC family fails and a baked one loads") {
        for (const bool baked : {false, true}) {
            CAPTURE(baked);
            font_project project = {};
            project.write_font(
              "a",
              u'\u0410',
              baked ? R"("render": {"mode": "RASTER", "raster": {"sizes": [20], "scales": [1]}})" : ""
            );
            CHECK(project.import_all().failures.empty());
            detail::install_glyph_rasteriser(nullptr);
            conjure::testing::log_capture logs = {};
            logs.allow_errors();
            const assets::asset_handle a = project.load("a");
            if (baked) {
                CHECK(a.state() == assets::asset_state::LOADED);
                CHECK(logs.count(core::log_level::ERR) == 0);
                continue;
            }
            CHECK(a.state() == assets::asset_state::FAILED);
            // The asset system's own code, with the loader's answer in the text.
            const core::error &failure = CONJURE_REQUIRE_NOT_NULL(project.manager->last_error(project.id_of("a")));
            CHECK(failure.is(assets::assets_error::LOAD_FAILED));
            CHECK(contains(failure.message(), "FONT_RASTERISER_MISSING"));
            // One ERROR, and the tofu family in its place.
            CHECK(logs.count(core::log_level::ERR) == 1);
            const assets::asset_ref<font_family> ref = project.manager->bind<font_family>(project.id_of("a"));
            CHECK(CONJURE_REQUIRE_NOT_NULL(project.manager->get_or_fallback(ref)).is_tofu());
        }
    }

    TEST_CASE("font_importer - a file that no longer matches its origin's SHA-256 warns") {
        // The digests are the published SHA-256 examples of "abc" and of the 56-byte text, whose padding needs a
        // second block, and that of a text longer than one block.
        constexpr std::string_view TWO_BLOCKS = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
        constexpr std::string_view MEMBERS =
          R"("licence": {"type": "OFL-1.1", "file": "OFL.txt", "noticeFile": "NOTICE"}, "origin": {"from": "PROJECT",)"
          R"( "sha256": {"OFL.txt": "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",)"
          R"( "NOTICE": "248D6A61D20638B8E5C026930C3E6039A33CE45964FF2167F6ECEDD419DB06C1"}})";
        text_import_fixture fixture = {};
        fixture.write("assets/fonts/OFL.txt", "abc");
        fixture.write("assets/fonts/NOTICE", TWO_BLOCKS);
        const font_family family = fixture.family_of(make_ligature_font(), MEMBERS);
        CHECK(fixture.warnings.empty());
        CHECK(family.licence().licenceText == "abc");
        CHECK(family.licence().noticeText == TWO_BLOCKS);

        fixture.write("assets/fonts/OFL.txt", "abd");
        CHECK(fixture.family_of(make_ligature_font(), MEMBERS).licence().licenceText == "abd");
        REQUIRE(fixture.warnings.size() == 1);
        CHECK(contains(fixture.warnings[0], "'OFL.txt'"));
        CHECK(contains(fixture.warnings[0], "SHA-256"));

        constexpr std::string_view LONG_TEXT =
          "abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmnoijklmnopjklmnopqklmnopqrlmnopqrsmnopqrst"
          "nopqrstu";
        fixture.write("assets/fonts/OFL.txt", LONG_TEXT);
        (void) fixture.family_of(
          make_ligature_font(),
          R"("licence": {"file": "OFL.txt"}, "origin": {"from": "PROJECT", "sha256": {"OFL.txt":)"
          R"( "cf5b16a778af8380036ce59e7b0492370b249b11e8f07a51afac45037afee9d1"}})"
        );
        CHECK(fixture.warnings.empty());
    }

    TEST_CASE("font_importer - a NOTICE file that is missing warns, and one that is not UTF-8 fails") {
        constexpr std::string_view MEMBERS = R"("licence": {"type": "Apache-2.0", "noticeFile": "NOTICE"})";
        text_import_fixture fixture = {};
        CHECK(fixture.family_of(make_ligature_font(), MEMBERS).licence().noticeText.empty());
        REQUIRE(fixture.warnings.size() == 1);
        CHECK(contains(fixture.warnings[0], "licence.noticeFile 'NOTICE'"));

        // The payload keeps whether the named file was read, in its twelfth byte (after the licence type), so an export
        // can tell it from a file that is empty and from a document that names none.
        constexpr usize UNREAD = 11;
        const auto payload_of = [&fixture](std::string_view members) {
            fixture.write("assets/fonts/test.font.json", font_document_text("face.ttf", members));
            const core::result<assets::import_output> imported =
              fixture.import(FONT_IMPORTER_ID, "fonts/test.font.json");
            CONJURE_REQUIRE_OK(imported);
            return imported.value().assets[0].payload;
        };
        const std::vector<std::byte> unread = payload_of(MEMBERS);
        CHECK(unread.at(UNREAD) == std::byte{1});
        CHECK(payload_of(R"("licence": {"type": "Apache-2.0"})").at(UNREAD) == std::byte{0});
        fixture.write("assets/fonts/NOTICE", "");
        CHECK(payload_of(MEMBERS).at(UNREAD) == std::byte{0});
        CHECK(fixture.warnings.empty());
        std::vector<std::byte> damaged = unread;
        damaged.at(UNREAD) = std::byte{2};
        CONJURE_CHECK_ERROR(fixture.load(damaged), core::error_code::PARSE_FAILURE);

        fixture.write("assets/fonts/NOTICE", std::vector<std::byte>{std::byte{0xFF}});
        const core::result<assets::import_output> refused = fixture.import(FONT_IMPORTER_ID, "fonts/test.font.json");
        CONJURE_CHECK_ERROR(refused, font_error::FONT_LICENCE_INVALID);
        CHECK(contains(refused.get_error().message(), "licence.noticeFile 'NOTICE'"));
    }

    TEST_CASE("font_family loader - a payload whose faces are out of order or incomplete is refused") {
        text_import_fixture fixture = {};
        const std::vector<std::byte> face = make_ligature_font();
        fixture.write("assets/fonts/face.ttf", face);
        fixture.write(
          "assets/fonts/test.font.json",
          faces_document_text(R"("regular": "face.ttf", "bold": "face.ttf")")
        );
        const core::result<assets::import_output> imported = fixture.import(FONT_IMPORTER_ID, "fonts/test.font.json");
        CONJURE_REQUIRE_OK(imported);
        const std::vector<std::byte> payload = imported.value().assets[0].payload;
        CONJURE_REQUIRE_OK(fixture.load(payload));

        // Both faces are the same file, so they take the same number of bytes and differ in the style byte only: the
        // second one starts that many bytes from the faces' end, and the first one as many before it, after the count.
        const std::span<const std::byte> bytes = std::span(payload).first(payload.size() - EMPTY_PREWARM_BYTES);
        usize faceSize = 0;
        for (usize size = face.size(); size * 2 + 4 < bytes.size() && faceSize == 0; ++size) {
            const usize second = bytes.size() - size;
            const bool same = bytes[second - size] == std::byte{0} && bytes[second] == std::byte{1} &&
              std::ranges::equal(bytes.subspan(second - size + 1, size - 1), bytes.subspan(second + 1));
            faceSize = same ? size : 0;
        }
        REQUIRE(faceSize != 0);
        const usize boldStyle = bytes.size() - faceSize;
        const usize regularStyle = boldStyle - faceSize;

        std::vector<std::byte> twoRegular = payload;
        twoRegular.at(boldStyle) = std::byte{0};
        CONJURE_CHECK_ERROR(fixture.load(twoRegular), core::error_code::PARSE_FAILURE);
        std::vector<std::byte> noRegular = payload;
        noRegular.at(regularStyle) = std::byte{2};
        CONJURE_CHECK_ERROR(fixture.load(noRegular), core::error_code::PARSE_FAILURE);
        std::vector<std::byte> unknownStyle = payload;
        unknownStyle.at(boldStyle) = std::byte{4};
        CONJURE_CHECK_ERROR(fixture.load(unknownStyle), core::error_code::PARSE_FAILURE);
        std::vector<std::byte> noFaces = payload;
        noFaces.at(regularStyle - 4) = std::byte{0};
        CONJURE_CHECK_ERROR(fixture.load(noFaces), core::error_code::PARSE_FAILURE);
        std::vector<std::byte> tooManyFaces = payload;
        tooManyFaces.at(regularStyle - 4) = std::byte{5};
        CONJURE_CHECK_ERROR(fixture.load(tooManyFaces), core::error_code::PARSE_FAILURE);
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
        // Without a 'name' or an 'OS/2' table the names are empty, and the font is a regular, installable one.
        for (const std::string_view name : {"style", "version", "copyright", "licence", "licenceUrl"}) {
            CAPTURE(name);
            CHECK(root[name].is_string());
            CHECK(root[name].as_string().empty());
        }
        CHECK(root["fsType"].as_u64() == 0);
        CHECK(root["weight"].as_u64() == 400);
        CHECK_FALSE(root["italic"].as_bool());
        CHECK_FALSE(root["variable"].as_bool());
        CHECK(root["coverage"]["BASIC_LATIN"].as_u64() == 12);
        CHECK(root["coverage"]["CJK_UNIFIED"].as_u64() == 0);

        fixture.write("assets/fonts/bad.ttf", "garbage");
        core::result<assets::import_output> bad = fixture.import(FONT_FILE_IMPORTER_ID, "fonts/bad.ttf");
        CONJURE_CHECK_ERROR(bad, font_error::FONT_FACE_INVALID);
        CHECK(contains(bad.get_error().message(), "assets://fonts/bad.ttf"));
    }

    TEST_CASE("font_file_importer - the names, the licence, the embedding bits, the weight and the slant are facts") {
        ligature_font_options options = {};
        options.nameRecords = {
            {.nameId = 0, .text = u"Copyright \u00A9 2020 A"},
            {.nameId = 1, .text = u"Test Semi"},
            {.nameId = 2, .text = u"Italic"},
            {.nameId = 5, .text = u"Version 1.002"},
            {.nameId = 13, .text = u"This Font Software is licensed under the SIL Open Font License, Version 1.1."},
            {.nameId = 14, .text = u"https://openfontlicense.org"},
        };
        options.extraTables = {{"OS/2", os2_table(600, 0x0002, 0x0001)}, {"fvar", std::vector<std::byte>(16)}};
        const core::json::document facts = file_facts(make_ligature_font(options));
        const core::json::value root = facts.root();
        CHECK(root["copyright"].as_string() == "Copyright \xC2\xA9 2020 A");
        CHECK(root["family"].as_string() == "Test Semi");
        CHECK(root["style"].as_string() == "Italic");
        CHECK(root["version"].as_string() == "Version 1.002");
        CHECK(contains(root["licence"].as_string(), "SIL Open Font License"));
        CHECK(root["licenceUrl"].as_string() == "https://openfontlicense.org");
        CHECK(root["fsType"].as_u64() == 2);
        CHECK(root["weight"].as_u64() == 600);
        CHECK(root["italic"].as_bool());
        CHECK(root["variable"].as_bool());

        // The typographic family and style, IDs 16 and 17, win over 1 and 2, wherever they stand.
        options.nameRecords.insert(
          options.nameRecords.begin(),
          test_name_record{.nameId = 17, .text = u"SemiBold Italic"}
        );
        options.nameRecords.push_back(test_name_record{.nameId = 16, .text = u"Test"});
        const core::json::document typographic = file_facts(make_ligature_font(options));
        CHECK(typographic.root()["family"].as_string() == "Test");
        CHECK(typographic.root()["style"].as_string() == "SemiBold Italic");

        // A font with Macintosh names only keeps the signs of its copyright line.
        options.nameRecords = {
            {.platform = 1, .encoding = 0, .language = 0, .nameId = 0, .text = u"\u00A9 A\u00A8 B\u00AA \u00E9"}
        };
        const core::json::document macintosh = file_facts(make_ligature_font(options));
        CHECK(macintosh.root()["copyright"].as_string() == "\xC2\xA9 A\xC2\xAE B\xE2\x84\xA2 ?");
    }

    TEST_CASE("font_file_importer - a name keeps a character of two units, and a damaged one what can be read of it") {
        // A 'name' table of one Windows family record: its header, the record, then 'text' as UTF-16.
        const auto family_of_record = [](std::u16string_view text, u32 length, u32 offset) {
            std::vector<u32> units = {0, 1, 18, 3, 1, 0x0409, 1, length, offset};
            units.insert(units.end(), text.begin(), text.end());
            std::vector<std::byte> table = {};
            for (const u32 unit : units) {
                table.push_back(static_cast<std::byte>((unit >> 8u) & 0xFFu));
                table.push_back(static_cast<std::byte>(unit & 0xFFu));
            }
            ligature_font_options options = {};
            options.extraTables = {{"name", std::move(table)}};
            return std::string(file_facts(make_ligature_font(options)).root()["family"].as_string());
        };
        CHECK(family_of_record(u"A\U0001F600B", 8, 0) == "A\xF0\x9F\x98\x80""B");
        constexpr std::array<char16_t, 3> LONE = {u'A', static_cast<char16_t>(0xD83D), u'B'};
        CHECK(family_of_record(std::u16string_view(LONE.data(), LONE.size()), 6, 0) == "A\xEF\xBF\xBD""B");
        // Five bytes: two characters and half of a third.
        CHECK(family_of_record(u"ABC", 5, 0) == "AB");
        // A text that would end past the table is none.
        CHECK(family_of_record(u"ABC", 6, 2).empty());
    }

    TEST_CASE("font_file_importer - weight and slant come from OS/2, and from 'head' without it") {
        struct expected_traits {
            u16 weight = 0;
            u16 selection = 0;
            u64 weightFact = 0;
            bool italic = false;
        };
        for (const expected_traits &expected : {
               expected_traits{.weight = 700, .selection = 0x0020, .weightFact = 700, .italic = false},
               expected_traits{.weight = 400, .selection = 0x0200, .weightFact = 400, .italic = true},      // oblique
               expected_traits{.weight = 0, .selection = 0x0001, .weightFact = 400, .italic = true},
             }) {
            CAPTURE(expected.weight);
            CAPTURE(expected.selection);
            ligature_font_options options = {};
            options.extraTables = {{"OS/2", os2_table(expected.weight, 0, expected.selection)}};
            const core::json::document facts = file_facts(make_ligature_font(options));
            CHECK(facts.root()["weight"].as_u64() == expected.weightFact);
            CHECK(facts.root()["italic"].as_bool() == expected.italic);
        }

        // 'head' says bold and italic in macStyle, 44 bytes in; a table too short for its fields is as none.
        ligature_font_options options = {};
        options.extraTables = {{"OS/2", std::vector<std::byte>(20)}};
        std::vector<std::byte> font = make_ligature_font(options);
        const core::result<opentype_font> parsed = opentype_font::parse(font);
        CONJURE_REQUIRE_OK(parsed);
        const std::span<const std::byte> head = parsed.value().table(opentype_tag("head"));
        const usize macStyle = static_cast<usize>(head.data() - parsed.value().data().data()) + 44;
        REQUIRE(macStyle + 2 <= font.size());
        font[macStyle + 1] = std::byte{3};
        const core::json::document facts = file_facts(font);
        CHECK(facts.root()["weight"].as_u64() == 700);
        CHECK(facts.root()["italic"].as_bool());
        CHECK(facts.root()["fsType"].as_u64() == 0);
    }

    TEST_CASE("font importers - an .otf with CFF outlines is a font file and a face, and a damaged one is refused") {
        ligature_font_options options = {};
        options.cffOutlines = true;
        options.kernPairs = standard_kern_pairs(options);
        const std::vector<std::byte> font = make_ligature_font(options);
        text_import_fixture fixture = {};
        fixture.write("assets/fonts/face.otf", font);
        const core::result<assets::import_output> file = fixture.import(FONT_FILE_IMPORTER_ID, "fonts/face.otf");
        CONJURE_REQUIRE_OK(file);
        CHECK(file.value().assets[0].displayName == "face");

        // The family cooks the metrics its .ttf twin has, and carries the .otf's own bytes for FreeType.
        fixture.write("assets/fonts/test.font.json", font_document_text("face.otf"));
        const font_family family = import_family(fixture);
        CHECK(fixture.warnings.empty());
        CHECK(std::ranges::equal(family.font_program(), font));
        options.cffOutlines = false;
        const font_family twin = fixture.family_of(make_ligature_font(options));
        for (const char32_t character : MUTATION_CHARACTERS) {
            CHECK(family.glyph_for(character) == twin.glyph_for(character));
            CHECK(family.advance(family.glyph_for(character)) == twin.advance(twin.glyph_for(character)));
        }
        const u16 letterA = glyph_id(ligature_glyph::LETTER_A);
        const u16 letterX = glyph_id(ligature_glyph::LETTER_X);
        CHECK(family.kerning(letterA, letterX) == -80);

        // A CID-keyed font, as large CJK families are, is a font file and a face too.
        options.cffOutlines = true;
        options.cffCidKeyed = true;
        const std::vector<std::byte> cidKeyed = make_ligature_font(options);
        fixture.write("assets/fonts/face.otf", cidKeyed);
        CONJURE_CHECK_OK(fixture.import(FONT_FILE_IMPORTER_ID, "fonts/face.otf"));
        fixture.write("assets/fonts/test.font.json", font_document_text("face.otf"));
        const font_family cidFamily = import_family(fixture);
        CHECK(std::ranges::equal(cidFamily.font_program(), cidKeyed));
        CHECK(cidFamily.glyph_for(U'a') == letterA);

        // The CFF table's record gives it a length of 40 bytes, inside the file and short of the outlines.
        std::vector<std::byte> truncated = font;
        const std::string_view text(reinterpret_cast<const char *>(truncated.data()), truncated.size());
        const usize record = text.find("CFF ");
        REQUIRE(record != std::string_view::npos);
        REQUIRE(record + 16 <= truncated.size());
        truncated[record + 12] = std::byte{0};
        truncated[record + 13] = std::byte{0};
        truncated[record + 14] = std::byte{0};
        truncated[record + 15] = std::byte{40};
        fixture.write("assets/fonts/face.otf", truncated);
        const core::result<assets::import_output> badFile = fixture.import(FONT_FILE_IMPORTER_ID, "fonts/face.otf");
        CONJURE_CHECK_ERROR(badFile, font_error::FONT_FACE_INVALID);
        CHECK(contains(badFile.get_error().message(), "assets://fonts/face.otf"));
        CHECK(contains(badFile.get_error().message(), "'CFF ' table is cut short"));
        fixture.write("assets/fonts/test.font.json", font_document_text("face.otf"));
        const core::result<assets::import_output> badFace = fixture.import(FONT_IMPORTER_ID, "fonts/test.font.json");
        CONJURE_CHECK_ERROR(badFace, font_error::FONT_FACE_INVALID);
        CHECK(contains(badFace.get_error().message(), "faces.regular 'face.otf'"));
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
            const character_map_rule rule =
              copy % 2 == 0 ? character_map_rule::OPENTYPE : character_map_rule::STB_TRUETYPE;
            const core::result<opentype_font> font = opentype_font::parse(mutated, rule);
            if (!font.has_value()) {
                ++refused;
                continue;
            }
            ++parsed;
            for (const char32_t character : MUTATION_CHARACTERS) {
                checksum += static_cast<u64>(font.value().glyph_for(character));
            }
            checksum += static_cast<u64>(font.value().characters().size());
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
        // Only the empty prewarm list follows the font program: every other copy mutates only the head and tables
        // before it.
        REQUIRE(payload.size() > face.size() + EMPTY_PREWARM_BYTES);
        const usize tablesEnd = payload.size() - EMPTY_PREWARM_BYTES - face.size();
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
