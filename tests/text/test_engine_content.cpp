#include "conjure/testing/doctest.h"
#include "text_test_support.h"

#include "conjure/text/font_document.h"
#include "conjure/text/register.h"
#include "conjure/text/text_layout.h"

#include "conjure/assets/asset_cache.h"
#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/assets/asset_types.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/vfs/file_system.h"
#include "conjure/core/vfs/memory_file_system.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/core/vfs/path_utils.h"

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The engine content installed beside the executable (<bin>/engine, engine/content/README.md; docs/design/
// 19_ui_system.md 12.8): every installed file has a committed meta naming its importer, no
// README is installed, and the engine font imports from the read-only folder through the asset database's engine
// mount without writing there.

using namespace conjure;
using namespace conjure::text;

namespace {
    constexpr std::string_view ENGINE_CONTENT_META_SUFFIX = ".meta";

    /// <summary>
    /// Every regular file under the installed engine content, relative to it, sorted.
    /// </summary>
    [[nodiscard]] std::vector<std::string> installed_files(core::vfs::file_system &content) {
        std::vector<std::string> files = {};
        const core::result<void> listed = content.enumerate(
          "",
          core::vfs::enumerate_flags::RECURSIVE | core::vfs::enumerate_flags::FILES,
          [&](std::string_view path, const core::vfs::file_stat &stat) {
              if (stat.isRegular) {
                  files.emplace_back(path);
              }
          }
        );
        REQUIRE(listed.has_value());
        std::sort(files.begin(), files.end());
        return files;
    }
}

TEST_SUITE("text/engine_content") {
    TEST_CASE("engine content - every installed file has a committed meta naming its importer, and no README") {
        core::vfs::native_file_system content(CONJURE_TEST_ENGINE_CONTENT_DIRECTORY, true);
        text::testing::text_import_fixture registries = {};
        const std::vector<std::string> files = installed_files(content);
        REQUIRE_FALSE(files.empty());

        usize fonts = 0;
        usize otherSources = 0;
        for (const std::string &file : files) {
            INFO(file);
            CHECK(core::vfs::path_utils::filename(file) != "README.md");
            if (assets::is_meta_path(file)) {
                const std::string source = file.substr(0, file.size() - ENGINE_CONTENT_META_SUFFIX.size());
                CHECK(std::binary_search(files.begin(), files.end(), source));
                continue;
            }

            const core::result<assets::asset_meta> meta = assets::read_asset_meta(content, assets::meta_path_of(file));
            REQUIRE(meta.has_value());
            CHECK_FALSE(meta.value().id.is_null());
            if (!file.starts_with("fonts/")) {
                ++otherSources;
                CHECK_FALSE(meta->importerId.empty());
                CHECK(meta->importerVersion > 0);
                continue;
            }
            ++fonts;
            const assets::asset_importer *importer = registries.importers.find(meta.value().importerId);
            REQUIRE(importer != nullptr);
            CHECK(meta.value().importerVersion == importer->version());
        }
        CHECK(fonts == 6);
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
        CHECK(otherSources == 8);
    #else
        CHECK(otherSources == 7);
    #endif
#else
        CHECK(otherSources == 0);
#endif
    }

    TEST_CASE("engine content - the engine font document is canonical and names Inter's four faces and its licence") {
        core::vfs::native_file_system content(CONJURE_TEST_ENGINE_CONTENT_DIRECTORY, true);
        const core::result<std::string> text = content.read_text_file("fonts/inter/inter.font.json");
        REQUIRE(text.has_value());
        const core::result<font_document> parsed = parse_font_document(text.value(), "fonts/inter/inter.font.json");
        REQUIRE(parsed.has_value());
        CHECK(write_font_document(parsed.value()) == text.value());

        const font_document &document = parsed.value();
        CHECK(document.name == "Inter");
        CHECK(document.faces.regular == "Inter-Regular.ttf");
        CHECK(document.faces.bold == "Inter-Bold.ttf");
        CHECK(document.faces.italic == "Inter-Italic.ttf");
        CHECK(document.faces.boldItalic == "Inter-BoldItalic.ttf");
        CHECK(document.effective_mode() == font_render_mode::DYNAMIC);
        REQUIRE(document.licence.has_value());
        CHECK(document.licence->type == font_licence_type::OFL_1_1);
        CHECK(document.licence->file == "LICENSE.txt");
        REQUIRE(document.glyphs.has_value());
        CHECK(document.glyphs->sets ==
          std::vector<font_glyph_set>{font_glyph_set::LATIN_1, font_glyph_set::GENERAL_PUNCTUATION});
    }

    TEST_CASE("engine content - the engine font imports through a read-only engine mount and writes nothing there") {
        core::vfs::native_file_system content(CONJURE_TEST_ENGINE_CONTENT_DIRECTORY, true);
        const std::vector<std::string> before = installed_files(content);
        text::testing::text_import_fixture registries = {};
        core::vfs::memory_file_system project = {};
        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc jobsDesc = {};
        jobsDesc.workerCount = 2;
        REQUIRE(jobs.start(jobsDesc).has_value());

        // This registry implements just the font importers. The headless application scans the whole mount.
        core::vfs::memory_file_system fonts = {};
        for (const std::string &file : before) {
            if (file.starts_with("fonts/")) {
                const auto source = content.read_file(file);
                REQUIRE(source.has_value());
                REQUIRE(fonts.write_file(file, source.value()).has_value());
            }
        }
        assets::asset_database database(project, registries.importers, registries.types, &jobs);
        REQUIRE(database.add_mount("assets", "assets").has_value());
        REQUIRE(database.add_mount("engine", "", fonts, true).has_value());
        REQUIRE(database.open(".conjure/cache", "test").has_value());
        const core::result<assets::scan_report> scanned = database.scan();
        REQUIRE(scanned.has_value());
        CHECK(scanned.value().metasCreated == 0);
        CHECK(scanned.value().invalidMetas == 0);
        CHECK(scanned.value().missingImporters == 0);
        const core::result<assets::import_report> imported = database.import_stale(jobs);
        REQUIRE(imported.has_value());
        CHECK(imported.value().failures.empty());
        CHECK(imported.value().warnings.empty());   // every project imports it, so a warning would show in each
        CHECK(database.record_count() == 6);
        for (const assets::asset_record &record : database.records()) {
            INFO(record.relativePath);
            CHECK(record.status == assets::asset_record_status::OK);
            CHECK(registries.types.find(record.type) != nullptr);
        }

        const std::optional<assets::asset_id> font = database.find_by_path("engine://fonts/inter/inter.font.json");
        REQUIRE(font.has_value());
        CHECK(database.type_of(*font) == assets::make_asset_type_id(FONT_TYPE_NAME));
        for (const std::string_view face : {"Regular", "Bold", "Italic", "BoldItalic"}) {
            CAPTURE(face);
            const std::string path = "engine://fonts/inter/Inter-" + std::string(face) + ".ttf";
            CHECK(database.owners_of_side_file(path) == std::vector{*font});
        }
        // The engine font has no glyph list: no project's characters belong in it.
        CHECK(database.owners_of_side_file("engine://fonts/inter/inter.glyphs.json").empty());
        CHECK(database.owners_of_side_file("engine://fonts/inter/LICENSE.txt") == std::vector{*font});
        const core::result<assets::cooked_blob> blob = database.cache()->read(*font);
        REQUIRE(blob.has_value());
        const core::result<font_family> family = registries.load(blob.value().payload);
        REQUIRE(family.has_value());
        CHECK(family.value().mode() == font_render_mode::DYNAMIC);
        CHECK(family.value().licence().type == font_licence_type::OFL_1_1);
        CHECK(family.value().licence().licenceText.find("SIL Open Font License") != std::string_view::npos);
        const u16 a = family.value().glyph_for(U'A');
        const u16 v = family.value().glyph_for(U'V');
        CHECK(family.value().kerning(a, v) == -140);
        CHECK(family.value().glyph_for(U'\u2014') != 0);
        // Characters outside the document's sets, which a price or a player's name may hold.
        CHECK(family.value().glyph_for(U'\u20AC') != 0);
        CHECK(family.value().glyph_for(U'\u0141') != 0);
        usize programBytes = 0;
        for (const font_face_style style : {font_face_style::REGULAR, font_face_style::BOLD, font_face_style::ITALIC,
               font_face_style::BOLD_ITALIC}) {
            CHECK(family.value().has_face(style));
            CHECK(family.value().units_per_em(style) == 2048);
            CHECK(family.value().glyph_for(U'A', style) != 0);
            programBytes += family.value().font_program(style).size();
        }
        CHECK(programBytes == 1674752);

        // A second scan finds every engine source unchanged: the hashes read the engine content, not the project.
        const core::result<assets::scan_report> rescanned = database.scan();
        REQUIRE(rescanned.has_value());
        CHECK(rescanned.value().stale.empty());
        CHECK(installed_files(fonts).size() == 12);
        jobs.stop();
        CHECK(installed_files(content) == before);
    }
}
