#include "conjure/testing/doctest.h"
#include "conjure/testing/truetype_builder.h"
#include "fake_glyph_rasteriser.h"
#include "text_test_support.h"

#include "conjure/text/glyph_pool.h"
#include "conjure/text/register.h"
#include "conjure/text/text_layout.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/assets/asset_type_registry.h"
#include "conjure/assets/assets_error.h"
#include "conjure/assets/cooked_blob.h"
#include "conjure/core/dynamic_library.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/runtime_loading.h"
#include "conjure/core/uuid.h"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// register.h (docs/design/19_ui_system.md 12.1.10, 12.1.14, 12.1.15): the three asset types with their flags, the
// importers and the extensions they claim (none for a licence text), the font type's tofu fallback and export
// inspector (the "freetype" component for DYNAMIC, one notice per family by its licence rule, a refusal of what the
// licence does not let a game ship), the types importing in an asset database, and the rasteriser's install and
// uninstall.

using namespace conjure;
using namespace conjure::text;
using namespace conjure::text::testing;
using conjure::testing::ligature_font_options;
using conjure::testing::make_ligature_font;

namespace {

    // A family's cooked payload, imported from a face (the test face by default) and the given document members.
    [[nodiscard]] std::vector<std::byte> font_payload(
      text_import_fixture &fixture,
      std::string_view members,
      const std::vector<std::byte> &face = make_ligature_font()
    ) {
        fixture.write("assets/fonts/face.ttf", face);
        fixture.write("assets/fonts/OFL.txt", "The licence text.\n");
        fixture.write("assets/fonts/test.font.json", font_document_text("face.ttf", members));
        core::result<assets::import_output> imported = fixture.import(FONT_IMPORTER_ID, "fonts/test.font.json");
        REQUIRE(imported.has_value());
        return imported.value().assets[0].payload;
    }

    [[nodiscard]] assets::asset_export_inspection inspect(
      const text_import_fixture &fixture,
      std::vector<std::byte> payload
    ) {
        const assets::asset_type_desc *font = fixture.types.find(FONT_TYPE_NAME);
        REQUIRE(font != nullptr);
        REQUIRE(static_cast<bool>(font->exportInspector));
        assets::cooked_blob_header header = {};
        header.type = font->id;
        const assets::cooked_blob blob = assets::make_cooked_blob(header, {}, std::move(payload));
        return font->exportInspector(blob, "assets://fonts/test.font.json");
    }
}

TEST_SUITE("text/register") {

    TEST_CASE("register_asset_types - three types, their flags, and the importers' ids and extensions") {
        text_import_fixture fixture = {};
        const assets::asset_type_desc *font = fixture.types.find(FONT_TYPE_NAME);
        const assets::asset_type_desc *file = fixture.types.find(FONT_FILE_TYPE_NAME);
        const assets::asset_type_desc *licence = fixture.types.find(FONT_LICENCE_TYPE_NAME);
        REQUIRE(font != nullptr);
        REQUIRE(file != nullptr);
        REQUIRE(licence != nullptr);
        CHECK(fixture.types.size() == 3);

        CHECK(font->id == assets::asset_type_traits<font_family>::id());
        const assets::asset_type_flags fontFlags =
          assets::asset_type_flags::COOK_WHEN_REFERENCED | assets::asset_type_flags::PINNED_FALLBACK |
          assets::asset_type_flags::RELOAD_WITH_DEPENDENCIES;
        CHECK(font->flags == fontFlags);
        CHECK(font->loader != nullptr);
        CHECK(static_cast<bool>(font->exportInspector));
        for (const assets::asset_type_desc *source : {file, licence}) {
            CHECK(source->flags == assets::asset_type_flags::EXCLUDE_FROM_PACK);
            CHECK(source->loader == nullptr);
            CHECK_FALSE(static_cast<bool>(source->exportInspector));
        }

        // The font type's fallback is the tofu family.
        core::result<assets::asset_payload> fallback = font->loader->create_fallback();
        CONJURE_REQUIRE_OK(fallback);
        REQUIRE(assets::payload_as<font_family>(fallback.value()) != nullptr);
        CHECK(assets::payload_as<font_family>(fallback.value())->is_tofu());

        // Importers by extension: a document, a .ttf and an .otf; a licence text's importer claims nothing, so a .txt
        // finds none and reaches it only through a .meta naming it.
        CHECK(fixture.importers.importers().size() == 3);
        CHECK(fixture.importers.find_for_path("fonts/inter.font.json")->id() == FONT_IMPORTER_ID);
        CHECK(fixture.importers.find_for_path("fonts/Inter-Regular.TTF")->id() == FONT_FILE_IMPORTER_ID);
        CHECK(fixture.importers.find_for_path("fonts/LICENSE.txt") == nullptr);
        CHECK(fixture.importers.find_for_path("fonts/face.otf")->id() == FONT_FILE_IMPORTER_ID);
        const assets::asset_importer *licenceImporter = fixture.importers.find(FONT_LICENCE_IMPORTER_ID);
        REQUIRE(licenceImporter != nullptr);
        CHECK(licenceImporter->extensions().empty());

        // A second registration is refused by the registry.
        CONJURE_CHECK_ERROR(
          register_asset_types(fixture.types, fixture.importers),
          assets::assets_error::TYPE_DUPLICATE
        );
    }

    TEST_CASE("font export inspector - a baked family needs no rasteriser in the exported game") {
        const scoped_fake_rasteriser fake = {};
        text_import_fixture fixture = {};
        for (const std::string_view mode : {"SDF", "RASTER"}) {
            CAPTURE(mode);
            const std::string members =
              R"("licence": {"type": "CC0-1.0"}, "render": {"mode": ")" + std::string(mode) + R"("})";
            const assets::asset_export_inspection inspection = inspect(fixture, font_payload(fixture, members));
            CHECK(inspection.refusal.empty());
            CHECK(inspection.runtimeComponents.empty());
        }
    }

    TEST_CASE("font export inspector - a font whose fallback is not in the project is refused, naming it") {
        text_import_fixture fixture = {};
        const std::string_view members =
          R"("licence": {"type": "CC0-1.0"}, "fallback": ["assets://fonts/gone.font.json"])";
        const assets::asset_export_inspection inspection = inspect(fixture, font_payload(fixture, members));
        CHECK(inspection.refusal.find("assets://fonts/gone.font.json") != std::string::npos);
        CHECK(inspection.refusal.find("licence") == std::string::npos);
    }

    TEST_CASE("font export inspector - a font ships by its licence type and its render mode") {
        const scoped_fake_rasteriser fake = {};
        struct licence_case {
            std::string_view type = {};     // "" for a document that declares no licence
            bool dynamicShips = false;
            bool bakedShips = false;
            std::string_view fix = {};      // the member the refusal of a DYNAMIC document names
        };
        constexpr licence_case CASES[] = {
          {.type = "OFL-1.1", .dynamicShips = true, .bakedShips = true},
          {.type = "Apache-2.0", .dynamicShips = true, .bakedShips = true},
          {.type = "MIT", .dynamicShips = true, .bakedShips = true},
          {.type = "Ubuntu-font-1.0", .dynamicShips = true, .bakedShips = true},
          {.type = "CC0-1.0", .dynamicShips = true, .bakedShips = true},
          {.type = "COMMERCIAL_EMBED", .dynamicShips = true, .bakedShips = true},
          {.type = "COMMERCIAL_BAKED", .dynamicShips = false, .bakedShips = true, .fix = "'render.mode'"},
          {.type = "COMMERCIAL_DESKTOP", .fix = "'licence.type'"},
          {.type = "UNDECLARED", .fix = "'licence.type'"},
          {.type = "", .fix = "'licence.type'"},
        };
        text_import_fixture fixture = {};
        for (const licence_case &tested : CASES) {
            for (const std::string_view mode : {"DYNAMIC", "SDF", "RASTER"}) {
                CAPTURE(tested.type);
                CAPTURE(mode);
                std::string members = R"("render": {"mode": ")" + std::string(mode) + R"("})";
                if (!tested.type.empty()) {
                    members += R"(, "licence": {"type": ")" + std::string(tested.type) + R"(", "file": "OFL.txt"})";
                }
                const assets::asset_export_inspection inspection = inspect(fixture, font_payload(fixture, members));
                const bool dynamic = mode == "DYNAMIC";
                CHECK(inspection.refusal.empty() == (dynamic ? tested.dynamicShips : tested.bakedShips));
                if (!inspection.refusal.empty()) {
                    CHECK(inspection.refusal.find(tested.fix) != std::string::npos);
                    CHECK(inspection.notices.empty());
                    CHECK(inspection.runtimeComponents.empty());
                }
            }
        }
    }

    TEST_CASE("font export inspector - a licence that requires its text is refused without it or its NOTICE file") {
        text_import_fixture fixture = {};
        fixture.write("assets/fonts/EMPTY.txt", "\n\n");
        // font_payload() writes OFL.txt; no case writes the others.
        const auto refusal_of = [&fixture](std::string_view licence) {
            const std::string members = R"("licence": )" + std::string(licence);
            return inspect(fixture, font_payload(fixture, members)).refusal;
        };
        CHECK(refusal_of(R"({"type": "MIT", "file": "OFL.txt"})").empty());
        for (const std::string_view licence : {R"({"type": "MIT"})", R"({"type": "MIT", "file": "gone.txt"})",
               R"({"type": "MIT", "file": "EMPTY.txt"})"}) {
            CAPTURE(licence);
            CHECK(refusal_of(licence).find("'licence.file'") != std::string::npos);
        }
        const std::string notice =
          refusal_of(R"({"type": "Apache-2.0", "file": "OFL.txt", "noticeFile": "gone-NOTICE"})");
        CHECK(notice.find("'licence.noticeFile'") != std::string::npos);
        CHECK(notice.find("'licence.file'") == std::string::npos);

        // Both reasons at once, so one export shows all there is to mend.
        const std::string both = refusal_of(R"({"type": "Apache-2.0", "noticeFile": "gone-NOTICE"})");
        CHECK(both.find("'licence.file'") != std::string::npos);
        CHECK(both.find("'licence.noticeFile'") != std::string::npos);

        // A type that lists no licence text needs none.
        CHECK(refusal_of(R"({"type": "CC0-1.0", "file": "gone.txt"})").empty());
        CHECK(refusal_of(R"({"type": "COMMERCIAL_EMBED"})").empty());
    }

    TEST_CASE("font export inspector - DYNAMIC names freetype and an open licence lists copyright and text") {
        text_import_fixture fixture = {};
        const assets::asset_export_inspection inspection = inspect(
          fixture,
          font_payload(
            fixture,
            R"("name": "Test Sans", "licence": {"type": "OFL-1.1", "file": "OFL.txt", "copyright": "Copyright A"})"
          )
        );
        CHECK(inspection.refusal.empty());
        REQUIRE(inspection.runtimeComponents.size() == 1);
        CHECK(inspection.runtimeComponents[0] == FREETYPE_COMPONENT);
        // The export copies the component the inspector names by the runtime's own name for it.
        CHECK(FREETYPE_COMPONENT == core::runtime_component_name(core::runtime_component::FREETYPE));
        REQUIRE(inspection.notices.size() == 1);
        CHECK(
          inspection.notices[0] ==
          "Test Sans (assets://fonts/test.font.json)\nSIL Open Font License 1.1\nCopyright A\n\nThe licence text."
        );
    }

    TEST_CASE("font export inspector - the notice follows the licence type's rule") {
        text_import_fixture fixture = {};

        // CC0 lists the family and its source only, and any type adds a notice that is not empty.
        const assets::asset_export_inspection cc0 = inspect(
          fixture,
          font_payload(fixture, R"("name": "Free", "licence": {"type": "CC0-1.0", "copyright": "Unused"})")
        );
        REQUIRE(cc0.notices.size() == 1);
        CHECK(cc0.notices[0] == "Free (assets://fonts/test.font.json)\nCC0 1.0 (public domain)");

        const assets::asset_export_inspection embed = inspect(
          fixture,
          font_payload(fixture, R"("name": "Paid", "licence": {"type": "COMMERCIAL_EMBED", "notice": "Licensed.\n"})")
        );
        REQUIRE(embed.notices.size() == 1);
        CHECK(embed.notices[0] == "Paid (assets://fonts/test.font.json)\nCommercial: may embed the font\n\nLicensed.");

        // The NOTICE file's text follows the licence text, then the document's own notice.
        fixture.write("assets/fonts/NOTICE", "Portions by B.\n");
        const assets::asset_export_inspection apache = inspect(
          fixture,
          font_payload(
            fixture,
            R"("name": "Open", "licence": {"type": "Apache-2.0", "file": "OFL.txt", "noticeFile": "NOTICE",)"
            R"( "copyright": "Copyright A", "notice": "Thanks."})"
          )
        );
        REQUIRE(apache.notices.size() == 1);
        CHECK(
          apache.notices[0] ==
          "Open (assets://fonts/test.font.json)\nApache License 2.0\nCopyright A\n\nThe licence text.\n\n"
          "Portions by B.\n\nThanks."
        );

        // A type that lists only a notice the document does not have gives no notice.
        const assets::asset_export_inspection silent = inspect(
          fixture,
          font_payload(fixture, R"("name": "Paid", "licence": {"type": "COMMERCIAL_EMBED", "notice": ""})")
        );
        CHECK(silent.notices.empty());
        CHECK(silent.runtimeComponents.size() == 1);

        // Without a "name" the family is named by the face's 'name' table, and without one by the document's file.
        ligature_font_options named = {};
        named.nameRecords = {{.nameId = 1, .text = u"Table Family"}};
        const assets::asset_export_inspection fromTable = inspect(
          fixture,
          font_payload(fixture, R"("licence": {"type": "CC0-1.0"})", make_ligature_font(named))
        );
        REQUIRE(fromTable.notices.size() == 1);
        CHECK(fromTable.notices[0] == "Table Family (assets://fonts/test.font.json)\nCC0 1.0 (public domain)");
        const assets::asset_export_inspection fromFile = inspect(
          fixture,
          font_payload(fixture, R"("licence": {"type": "CC0-1.0"})")
        );
        REQUIRE(fromFile.notices.size() == 1);
        CHECK(fromFile.notices[0] == "test (assets://fonts/test.font.json)\nCC0 1.0 (public domain)");

        // A damaged payload is refused, naming why.
        const assets::asset_export_inspection damaged = inspect(fixture, bytes_of("nonsense"));
        CHECK_FALSE(damaged.refusal.empty());
    }

    TEST_CASE("register_asset_types - a database imports documents, font files and a licence its .meta names") {
        text_import_fixture fixture = {};
        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc jobsDesc = {};
        jobsDesc.workerCount = 0;
        CONJURE_REQUIRE_OK(jobs.start(jobsDesc));
        {
            assets::asset_database database(fixture.fileSystem, fixture.importers, fixture.types, &jobs);
            CONJURE_REQUIRE_OK(database.add_mount("assets", "assets"));
            CONJURE_REQUIRE_OK(database.open(".conjure/cache", "test"));
            fixture.write("assets/fonts/face.ttf", make_ligature_font());
            fixture.write("assets/fonts/LICENSE.txt", "Licence\n");
            fixture.write("assets/fonts/notes.txt", "a project's own text file");
            fixture.write(
              "assets/fonts/test.font.json",
              font_document_text("face.ttf", R"("licence": {"type": "OFL-1.1", "file": "LICENSE.txt"})")
            );
            assets::asset_meta licenceMeta = {};
            licenceMeta.id = core::uuid(0x1CE, 0x7E7);
            licenceMeta.importerId = std::string(FONT_LICENCE_IMPORTER_ID);
            licenceMeta.importerVersion = 1;
            CONJURE_REQUIRE_OK(
              assets::write_asset_meta(fixture.fileSystem, "assets/fonts/LICENSE.txt.meta", licenceMeta)
            );

            CONJURE_REQUIRE_OK(database.scan());
            core::result<assets::import_report> report = database.import_stale(jobs);
            CONJURE_REQUIRE_OK(report);
            CHECK(report.value().failures.empty());

            const std::optional<assets::asset_id> document = database.find_by_path("assets://fonts/test.font.json");
            const std::optional<assets::asset_id> face = database.find_by_path("assets://fonts/face.ttf");
            const std::optional<assets::asset_id> licence = database.find_by_path("assets://fonts/LICENSE.txt");
            const std::optional<assets::asset_id> notes = database.find_by_path("assets://fonts/notes.txt");
            REQUIRE(document.has_value());
            REQUIRE(face.has_value());
            REQUIRE(licence.has_value());
            REQUIRE(notes.has_value());
            CHECK(*licence == core::uuid(0x1CE, 0x7E7));
            CHECK(database.type_of(*document) == assets::make_asset_type_id(FONT_TYPE_NAME));
            CHECK(database.type_of(*face) == assets::make_asset_type_id(FONT_FILE_TYPE_NAME));
            CHECK(database.type_of(*licence) == assets::make_asset_type_id(FONT_LICENCE_TYPE_NAME));
            for (const assets::asset_id &id : {*document, *face, *licence}) {
                CHECK(database.status_of(id) == assets::asset_record_status::OK);
            }
            CHECK(database.status_of(*notes) == assets::asset_record_status::NO_IMPORTER);
        }
        jobs.stop();
    }

    TEST_CASE("register - uninstall_glyph_rasteriser removes the installed rasteriser and a glyph pool then queues "
              "nothing") {
        text_import_fixture fixture = {};
        const font_family family = fixture.family_of(make_ligature_font());
        glyph_key key = {};
        key.family = family.identity();
        key.sizeQuarterPx = 64;
        key.glyph = 5;

        const std::shared_ptr<fake_glyph_rasteriser> fake = std::make_shared<fake_glyph_rasteriser>();
        detail::install_glyph_rasteriser(fake);
        CHECK(detail::installed_glyph_rasteriser() == fake);
        uninstall_glyph_rasteriser();
        CHECK(detail::installed_glyph_rasteriser() == nullptr);

        glyph_pool pool = {};
        pool.begin_frame();
        const glyph_lookup found = pool.lookup(family, key);
        CHECK(found.status == glyph_lookup_status::REQUESTED);
        CHECK(found.request == NO_GLYPH_REQUEST);
        pool.rasterise(nullptr);
        CHECK(fake->counters().contextsCreated == 0);
        CHECK(pool.stats().glyphsRasterised == 0);
    }

    TEST_CASE("register - install_freetype_component refuses an unloaded library and a library without the "
              "component's entry points, keeping the installed rasteriser") {
        const scoped_fake_rasteriser fake = {};
        const std::shared_ptr<detail::glyph_rasteriser> installed = detail::installed_glyph_rasteriser();
        REQUIRE(installed != nullptr);

        const core::dynamic_library unloaded = {};
        const core::result<void> refused = install_freetype_component(unloaded);
        REQUIRE_FALSE(refused.has_value());
        CONJURE_CHECK_ERROR(refused, core::error_code::INVALID_ARGUMENT);
        CHECK(detail::installed_glyph_rasteriser() == installed);

#if defined(_WIN32)
        const char *systemLibrary = "kernel32.dll";
#elif defined(__linux__)
        const char *systemLibrary = "libc.so.6";
#else
        const char *systemLibrary = nullptr;
#endif
        if (systemLibrary == nullptr) {
            return;
        }
        core::result<core::dynamic_library> library = core::dynamic_library::load(systemLibrary);
        CONJURE_REQUIRE_OK(library);
        const core::result<void> foreign = install_freetype_component(library.value());
        CONJURE_CHECK_ERROR(foreign, font_error::FONT_RASTERISER_MISMATCH);
        REQUIRE_FALSE(foreign.has_value());
        CHECK(foreign.get_error().message().find("conjure_freetype_identity") != std::string::npos);
        CHECK(detail::installed_glyph_rasteriser() == installed);
    }
}
