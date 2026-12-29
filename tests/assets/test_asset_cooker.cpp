#include "conjure/testing/doctest.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"
#include "assets_test_support.h"

#include "conjure/assets/asset_cooker.h"
#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_pack.h"
#include "conjure/assets/asset_type_registry.h"
#include "conjure/assets/binary_asset.h"
#include "conjure/core/json/document.h"
#include "conjure/core/vfs/memory_file_system.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/core/vfs/path_utils.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::assets;
using namespace conjure::assets::testing;

namespace {
    /// <summary>
    /// The payload of a test-local type registered with COOK_WHEN_REFERENCED, as the font and UI types are.
    /// </summary>
    struct cooker_referenced_asset {
        std::string content = {};
    };
}

CONJURE_DECLARE_ASSET_TYPE(cooker_referenced_asset, "conjure.test.cook_when_referenced");

namespace {
    constexpr std::array<std::string_view, 1> COOKER_REFERENCED_EXTENSIONS = {".cwr"};

    /// <summary>
    /// Imports a ".cwr" file as a cooker_referenced_asset whose payload is the file's bytes; fails a file that starts
    /// with "broken".
    /// </summary>
    class cooker_referenced_importer final : public asset_importer {
        public:
            [[nodiscard]] std::string_view id() const noexcept override {
                return "conjure.test.cook_when_referenced";
            }

            [[nodiscard]] u32 version() const noexcept override {
                return 1;
            }

            [[nodiscard]] std::span<const std::string_view> extensions() const noexcept override {
                return COOKER_REFERENCED_EXTENSIONS;
            }

            [[nodiscard]] core::json::document default_settings() const override {
                return core::json::object({});
            }

            [[nodiscard]] core::result<import_output> import(import_context &context) const override {
                imported_asset primary = {};
                primary.type = asset_type_traits<cooker_referenced_asset>::id();
                primary.displayName = std::string(core::vfs::path_utils::stem(context.source_path()));
                const std::span<const std::byte> source = context.source_bytes();
                if (text_of(source).starts_with("broken")) {
                    return core::error(core::error_code::INVALID_ARGUMENT, "the source is broken");
                }
                primary.payload.assign(source.begin(), source.end());
                import_output output = {};
                output.assets.push_back(std::move(primary));
                return output;
            }
    };

    constexpr std::array<std::string_view, 1> COOKER_SOURCE_EXTENSIONS = {".src"};
    constexpr std::string_view COOKER_SOURCE_NAME = "conjure.test.never_packed";

    /// <summary>
    /// Imports a ".src" file as an asset of an EXCLUDE_FROM_PACK type and says so (never_packed), as the importers of
    /// scripts do.
    /// </summary>
    class cooker_source_importer final : public asset_importer {
        public:
            [[nodiscard]] std::string_view id() const noexcept override {
                return COOKER_SOURCE_NAME;
            }

            [[nodiscard]] u32 version() const noexcept override {
                return 1;
            }

            [[nodiscard]] std::span<const std::string_view> extensions() const noexcept override {
                return COOKER_SOURCE_EXTENSIONS;
            }

            [[nodiscard]] bool never_packed() const noexcept override {
                return true;
            }

            [[nodiscard]] core::result<import_output> import(import_context &) const override {
                imported_asset primary = {};
                primary.type = make_asset_type_id(COOKER_SOURCE_NAME);
                import_output output = {};
                output.assets.push_back(std::move(primary));
                return output;
            }
    };

    struct cook_fixture {
        pipeline_fixture pipeline;
        asset_cooker cooker;
        asset_id leaf = {};
        asset_id mid = {};
        asset_id top = {};
        asset_id alone = {};

        cook_fixture(u32 workers = 0, bool scanNow = true) :
            pipeline(workers),
            cooker(*pipeline.database, pipeline.cache(), *pipeline.fileSystem, pipeline.jobs) {
            pipeline.write_source("leaf.ta", "leaf");
            pipeline.write_source("mid.ta", "dep-path leaf.ta\nmid");
            pipeline.write_source("top.ta", "dep-path mid.ta\ntop");
            pipeline.write_source("alone.ta", "alone");
            if (scanNow) {
                scan();
            }
        }

        void scan() {
            CONJURE_REQUIRE_OK(pipeline.database->scan());
            leaf = pipeline.id_of("leaf.ta");
            mid = pipeline.id_of("mid.ta");
            top = pipeline.id_of("top.ta");
            alone = pipeline.id_of("alone.ta");
        }

        cook_settings settings_for(std::vector<asset_id> roots) const {
            cook_settings settings = {};
            settings.outputDirectory = "export";
            settings.platform = "test";
            settings.roots = std::move(roots);
            return settings;
        }

        pack_reader open_pack(std::string_view directory = "export") {
            pack_reader reader = {};
            CONJURE_REQUIRE_OK(reader.open(*pipeline.fileSystem, std::string(directory) + "/content.cpak"));
            return reader;
        }
    };

    bool has_warning(const cook_report &report, std::string_view text) {
        return std::find(report.warnings.begin(), report.warnings.end(), text) != report.warnings.end();
    }

    // What a failure says of a file no importer reads and of one whose .meta cannot be used.
    constexpr std::string_view UNREADABLE_KIND =
      "the engine cannot read this kind of file: take it out of what names it, or save it in a format the engine reads";
    constexpr std::string_view DAMAGED_META =
      "its .meta file is missing or damaged, as the log says: put the right one back, or delete it for a new one, "
      "whose new id nothing names yet";

    /// <summary>
    /// A cook_fixture whose pipeline also imports ".cwr" files as the COOK_WHEN_REFERENCED test type, with the
    /// given export inspector, and whose .ta type has the given inspector too (empty: none). Not scanned yet.
    /// </summary>
    struct referenced_fixture : cook_fixture {
        referenced_fixture() :
            referenced_fixture(asset_export_inspector{}) {}

        explicit referenced_fixture(
          asset_export_inspector referencedInspector,
          asset_export_inspector textInspector = {}
        ) :
            cook_fixture(0, false) {
            CONJURE_REQUIRE_OK(pipeline.importers.register_importer(std::make_unique<cooker_referenced_importer>()));
            asset_type_desc referenced = {};
            referenced.id = asset_type_traits<cooker_referenced_asset>::id();
            referenced.name = std::string(asset_type_traits<cooker_referenced_asset>::NAME);
            referenced.flags = asset_type_flags::COOK_WHEN_REFERENCED;
            referenced.exportInspector = std::move(referencedInspector);
            CONJURE_REQUIRE_OK(pipeline.manager->types().register_type(std::move(referenced)));
            if (textInspector) {
                asset_type_registry &types = pipeline.manager->types();
                CONJURE_REQUIRE_OK(types.unregister_type(asset_type_traits<test_asset>::id()));
                asset_type_desc text = make_asset_type_desc<test_asset>(std::make_unique<test_loader>(), 1);
                text.exportInspector = std::move(textInspector);
                CONJURE_REQUIRE_OK(types.register_type(std::move(text)));
            }
        }

        /// <summary>
        /// Writes a file under the engine mount ("engine/<relative>") and returns its asset path.
        /// </summary>
        std::string write_engine(std::string_view relativePath, std::string_view text) {
            const std::string path = std::string("engine/") + std::string(relativePath);
            CONJURE_REQUIRE_OK(pipeline.fileSystem->write_file(path, bytes_of(text)));
            return std::string("engine://") + std::string(relativePath);
        }

        /// <summary>
        /// The uuid of a scanned record by asset path ("engine://a.cwr"); fails the case when unknown.
        /// </summary>
        [[nodiscard]] asset_id id_at(std::string_view assetPath) const {
            const std::optional<asset_id> id = pipeline.database->find_by_path(assetPath);
            REQUIRE(id.has_value());
            return *id;
        }
    };

    /// <summary>
    /// What modules_fixture mounts: a base of its own, so that it outlives the database.
    /// </summary>
    struct modules_files {
        core::vfs::memory_file_system modules = {};
    };

    /// <summary>
    /// A referenced_fixture with a third mount over a file system of its own, "modules://", as the engine mounts the
    /// content folders of the modules: "modules://alpha/a.ta" is a file of the module alpha. Scanned.
    /// </summary>
    struct modules_fixture : modules_files, referenced_fixture {
        explicit modules_fixture(std::span<const std::pair<std::string_view, std::string_view>> files) {
            for (const std::pair<std::string_view, std::string_view> &file : files) {
                CONJURE_REQUIRE_OK(modules.write_file(file.first, bytes_of(file.second)));
            }
            CONJURE_REQUIRE_OK(pipeline.database->add_mount("modules", "", modules, false));
            scan();
        }

        /// <summary>
        /// Whether the pack of the last cook holds the asset of a path.
        /// </summary>
        [[nodiscard]] bool packed(std::string_view assetPath) {
            return open_pack().find(id_at(assetPath)) != nullptr;
        }
    };

    /// <summary>
    /// An inspector that names the member and its payload in a notice, needs the components the payload's words
    /// after "needs" name, and refuses a payload that starts with "refuse".
    /// </summary>
    asset_export_inspection cooker_inspect(const cooked_blob &blob, std::string_view assetPath) {
        const std::string content = text_of(blob.payload);
        asset_export_inspection inspection = {};
        inspection.notices.push_back(std::string("ships ") + std::string(assetPath));
        inspection.notices.push_back("a notice every member gives");
        const usize needs = content.find("needs ");
        if (needs != std::string::npos) {
            std::string rest = content.substr(needs + 6);
            usize start = 0;
            while (start < rest.size()) {
                const usize end = std::min(rest.find(' ', start), rest.size());
                inspection.runtimeComponents.push_back(rest.substr(start, end - start));
                start = end + 1;
            }
        }
        if (content.starts_with("refuse")) {
            inspection.refusal = std::string("refused ") + std::string(assetPath);
        }
        return inspection;
    }
}

TEST_SUITE("assets/asset_cooker") {

    TEST_CASE("cook_snapshot - saves and new or deleted sources after the scan belong to the next export") {
        cook_fixture fixture = {};
        auto &project = fixture.pipeline;
        auto all = fixture.settings_for({});
        all.includeAll = true;
        const auto baseline = fixture.cooker.cook(all);
        CONJURE_REQUIRE_OK(baseline);
        project.write_source("leaf.ta", "before capture");
        const auto reference = fixture.cooker.cook(all);
        CONJURE_REQUIRE_OK(reference);
        cook_snapshot capture(*project.database, {});
        const auto scan = capture.scan();
        CONJURE_REQUIRE_OK(scan);
        CHECK(reference->contentHash != baseline->contentHash);
        project.write_source("leaf.ta", "after capture");
        project.write_source("later.ta", "new");
        CONJURE_REQUIRE_OK(project.fileSystem->remove("assets/alone.ta"));
        CONJURE_REQUIRE_OK(project.fileSystem->remove("assets/leaf.ta.meta"));
        auto &database = capture.database();
        asset_cooker cooker(database, *database.cache(), *project.fileSystem, project.jobs);
        const auto result = cooker.cook_scanned(all, *scan);
        CONJURE_REQUIRE_OK(result);
        CHECK(result->contentHash == reference->contentHash);
        CHECK(result->assetCount == 4);
        CHECK(capture.changed_input().empty());
        CHECK_FALSE(project.fileSystem->exists("assets/leaf.ta.meta"));
    }

    TEST_CASE("cook_snapshot - a reimport cannot replace a captured cache entry") {
        cook_fixture fixture = {};
        auto &project = fixture.pipeline;
        project.write_source("alone.ta", std::string(80000, 'a'));
        const auto settings = fixture.settings_for({fixture.alone});
        const auto earlier = fixture.cooker.cook(settings);
        CONJURE_REQUIRE_OK(earlier);
        cook_snapshot capture(*project.database, {});
        const auto scan = capture.scan();
        CONJURE_REQUIRE_OK(scan);
        project.write_source("alone.ta", std::string(80000, 'b'));
        const auto newer = fixture.cooker.cook(settings);
        CONJURE_REQUIRE_OK(newer);
        REQUIRE(earlier->contentHash != newer->contentHash);
        auto &database = capture.database();
        asset_cooker cooker(database, *database.cache(), *project.fileSystem, project.jobs);
        const auto result = cooker.cook_scanned(settings, *scan);
        CONJURE_REQUIRE_OK(result);
        CHECK(result->contentHash == earlier->contentHash);
        CHECK(capture.changed_input().empty());
    }

    TEST_CASE("cook_snapshot - only a changed large file still needed by an import stops the cook") {
        cook_fixture fixture = {};
        auto &project = fixture.pipeline;
        project.write_source("alone.ta", std::string(80000, 'a'));
        cook_snapshot capture(*project.database, {});
        const auto scan = capture.scan();
        CONJURE_REQUIRE_OK(scan);
        project.write_source("alone.ta", std::string(80000, 'b'));
        auto &database = capture.database();
        asset_cooker cooker(database, *database.cache(), *project.fileSystem, project.jobs);
        SUBCASE("unreferenced") {
            CONJURE_REQUIRE_OK(cooker.cook_scanned(fixture.settings_for({fixture.leaf}), *scan));
            CHECK(capture.changed_input().empty());
        }
        SUBCASE("needed") {
            const auto result = cooker.cook_scanned(fixture.settings_for({fixture.alone}), *scan);
            CHECK_FALSE(result.has_value());
            CHECK(capture.changed_input() ==
              "'assets/alone.ta' changed while the game was exported. Export again to include the change.");
            CHECK_FALSE(project.fileSystem->exists("export/content.cpak"));
        }
    }

    TEST_CASE("cook_snapshot - a warm scan and cached cook open no source files") {
        pipeline_fixture project(PROBED_DATABASE);
        project.write_source("small.ta", "small");
        project.write_source("large.ta", std::string(80000, 'a'));
        project.scan_and_import();
        project.probe.reset_counts();
        cook_snapshot capture(*project.database, {});
        const auto scan = capture.scan();
        CONJURE_REQUIRE_OK(scan);
        using operation = probe_file_system::operation;
        const auto checkReads = [&] {
            CHECK(project.probe.count(operation::OPEN_READ, "assets/") == 0);
            CHECK(project.probe.count(operation::READ_FILE, "assets/") ==
              project.probe.count(operation::READ_FILE, ".ta.meta"));
        };
        checkReads();
        auto &database = capture.database();
        asset_cooker cooker(database, *database.cache(), *project.fileSystem, project.jobs);
        cook_settings settings = {};
        settings.includeAll = true;
        settings.outputDirectory = "export";
        const auto cooked = cooker.cook_scanned(settings, *scan);
        CONJURE_REQUIRE_OK(cooked);
        CHECK(cooked->assetCount == 2);
        checkReads();
    }

    TEST_CASE("cook_snapshot - a changed small source still needed by an import stops the export") {
        cook_fixture fixture = {};
        auto &project = fixture.pipeline;
        project.write_source("alone.ta", "before");
        cook_snapshot capture(*project.database, {});
        const auto scan = capture.scan();
        CONJURE_REQUIRE_OK(scan);
        SUBCASE("saved") {
            project.write_source("alone.ta", "after");
        }
        SUBCASE("deleted") {
            CONJURE_REQUIRE_OK(project.fileSystem->remove("assets/alone.ta"));
        }
        auto &database = capture.database();
        asset_cooker cooker(database, *database.cache(), *project.fileSystem, project.jobs);
        const auto result = cooker.cook_scanned(fixture.settings_for({fixture.alone}), *scan);
        CHECK_FALSE(result.has_value());
        CHECK(capture.changed_input() ==
          "'assets/alone.ta' changed while the game was exported. Export again to include the change.");
        CHECK_FALSE(project.fileSystem->exists("export/content.cpak"));
    }

    TEST_CASE("cook_snapshot - both readers catch an edit with the original size and date") {
        conjure::testing::temp_directory folder("cook_digest");
        core::vfs::native_file_system files(folder.path());
        pipeline_fixture project(files);
        const auto path = conjure::testing::extended_length_path(folder.path() / "assets" / "digest.ta");
        CONJURE_REQUIRE_OK(files.write_text_file("assets/digest.ta", "old"));
        project.scan_and_import();
        std::error_code error = {};
        const auto stamp = std::filesystem::last_write_time(path, error);
        REQUIRE_FALSE(error);
        cook_snapshot capture(*project.database, {});
        CONJURE_REQUIRE_OK(capture.scan());
        auto &view = capture.database().vfs();
        CONJURE_REQUIRE_OK(view.open_read("assets/digest.ta"));
        CONJURE_REQUIRE_OK(files.write_text_file("assets/digest.ta", "new"));
        std::filesystem::last_write_time(path, stamp, error);
        REQUIRE_FALSE(error);
        const auto before = view.stat("assets/digest.ta");
        const auto now = files.stat("assets/digest.ta");
        CONJURE_REQUIRE_OK(before);
        CONJURE_REQUIRE_OK(now);
        REQUIRE(before->size == now->size);
        REQUIRE(before->writeTimeNanoseconds == now->writeTimeNanoseconds);
        SUBCASE("whole file") {
            CHECK_FALSE(view.read_file("assets/digest.ta").has_value());
        }
        SUBCASE("open handle") {
            CHECK_FALSE(view.open_read("assets/digest.ta").has_value());
        }
        CHECK(capture.changed_input() ==
          "'assets/digest.ta' changed while the game was exported. Export again to include the change.");
    }

    TEST_CASE("cook_snapshot - large cache entries retain at most half the file limit") {
        pipeline_fixture project(PROBED_DATABASE);
        project.write_source("first.ta", std::string(80000, 'a'));
        project.write_source("second.ta", std::string(80000, 'b'));
        project.write_source("third.ta", std::string(80000, 'c'));
        project.scan_and_import();
        project.probe.reset_counts();
        cook_control control = {};
        control.openFileLimit = 2;
        cook_snapshot capture(*project.database, std::move(control));
        const auto scan = capture.scan();
        CONJURE_REQUIRE_OK(scan);
        CHECK(project.probe.peak_reads() == 2);   // one retained and one short-lived
        auto &database = capture.database();
        asset_cooker cooker(database, *database.cache(), *project.fileSystem, project.jobs);
        cook_settings settings = {};
        settings.includeAll = true;
        settings.outputDirectory = "export";
        const auto cooked = cooker.cook_scanned(settings, *scan);
        CONJURE_REQUIRE_OK(cooked);
        CHECK(cooked->assetCount == 3);
        CHECK(project.probe.peak_reads() == 2);
        CHECK(capture.changed_input().empty());
    }

    TEST_CASE("cook_snapshot - only an unchanged sidecar receives newly imported part ids") {
        cook_fixture fixture = {};
        auto &project = fixture.pipeline;
        project.write_source("alone.ta", "sub handle\ncup");
        cook_snapshot capture(*project.database, {});
        const auto scan = capture.scan();
        CONJURE_REQUIRE_OK(scan);
        auto &database = capture.database();
        asset_cooker cooker(database, *database.cache(), *project.fileSystem, project.jobs);
        CONJURE_REQUIRE_OK(cooker.cook_scanned(fixture.settings_for({fixture.alone}), *scan));
        const auto path = "assets/alone.ta.meta";
        const auto old = project.fileSystem->read_text_file(path);
        const auto staged = database.vfs().read_text_file(path);
        CONJURE_REQUIRE_OK(old);
        CONJURE_REQUIRE_OK(staged);
        REQUIRE(*old != *staged);
        std::string expected = *staged;
        SUBCASE("unchanged") {}
        SUBCASE("saved while cooking") {
            expected = *old + "\n";
            CONJURE_REQUIRE_OK(project.fileSystem->write_text_file(path, expected));
        }
        CONJURE_REQUIRE_OK(capture.publish_metadata());
        const auto result = project.fileSystem->read_text_file(path);
        CONJURE_REQUIRE_OK(result);
        CHECK(*result == expected);
    }

    TEST_CASE("cook_snapshot - a replaced overflow blob names its source and leaves no pack") {
        cook_fixture fixture = {};
        auto &project = fixture.pipeline;
        project.write_source("alone.ta", std::string(80000, 'a'));
        const auto settings = fixture.settings_for({fixture.alone});
        CONJURE_REQUIRE_OK(fixture.cooker.cook(settings));
        cook_control control = {};
        control.openFileLimit = 1;   // no retained handles
        cook_snapshot capture(*project.database, std::move(control));
        const auto scan = capture.scan();
        CONJURE_REQUIRE_OK(scan);
        project.write_source("alone.ta", std::string(80000, 'b'));
        project.scan_and_import();
        auto &database = capture.database();
        asset_cooker cooker(database, *database.cache(), *project.fileSystem, project.jobs);
        auto staged = settings;
        staged.outputDirectory = "staged";
        const auto result = cooker.cook_scanned(staged, *scan);
        CHECK_FALSE(result.has_value());
        CHECK(capture.changed_input() ==
          "'assets/alone.ta' changed while the game was exported. Export again to include the change.");
        CHECK_FALSE(project.fileSystem->exists("staged/content.cpak"));
    }

    TEST_CASE("cook_snapshot - cancellation at a member boundary writes nothing") {
        cook_fixture fixture = {};
        auto &project = fixture.pipeline;
        cook_control control = {};
        u64 reads = 0;
        control.progress = [&](cook_part part, u64 done, u64) {
            if (part == cook_part::READING) {
                ++reads;
                return done == 0;
            }
            return true;
        };
        cook_snapshot capture(*project.database, std::move(control));
        const auto scan = capture.scan();
        CONJURE_REQUIRE_OK(scan);
        auto &database = capture.database();
        asset_cooker cooker(database, *database.cache(), *project.fileSystem, project.jobs);
        const auto result = cooker.cook_scanned(fixture.settings_for({fixture.top}), *scan);
        CONJURE_CHECK_ERROR(result, core::error_code::CANCELLED);
        CHECK(reads == 2);
        CHECK_FALSE(project.fileSystem->exists("export/content.cpak"));
    }

    TEST_CASE("cook_snapshot - touching a needed source without changing its bytes still exports") {
        cook_fixture fixture = {};
        auto &project = fixture.pipeline;
        project.write_source("alone.ta", "same bytes");
        cook_snapshot capture(*project.database, {});
        const auto scan = capture.scan();
        CONJURE_REQUIRE_OK(scan);
        auto &database = capture.database();
        const auto before = database.vfs().stat("assets/alone.ta");
        CONJURE_REQUIRE_OK(before);
        project.write_source("alone.ta", "same bytes");
        const auto now = project.fileSystem->stat("assets/alone.ta");
        CONJURE_REQUIRE_OK(now);
        REQUIRE(before->writeTimeNanoseconds != now->writeTimeNanoseconds);
        asset_cooker cooker(database, *database.cache(), *project.fileSystem, project.jobs);
        const auto result = cooker.cook_scanned(fixture.settings_for({fixture.alone}), *scan);
        CONJURE_REQUIRE_OK(result);
        CHECK(capture.changed_input().empty());
        CHECK(result->assetCount == 1);
        CHECK(project.fileSystem->exists("export/content.cpak"));
    }

    TEST_CASE("asset_cooker - the closure from the roots excludes unreferenced assets") {
        cook_fixture fixture = {};
        core::result<cook_report> report = fixture.cooker.cook(fixture.settings_for({fixture.top}));
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().assetCount == 3);
        CHECK(report.value().failures.empty());
        CHECK(report.value().packBytes > 0);
        CHECK(fixture.pipeline.fileSystem->exists("export/content.cpak"));
        CHECK(fixture.pipeline.fileSystem->exists("export/manifest.json"));
        CHECK_FALSE(fixture.pipeline.fileSystem->exists("export/content.cpak.tmp"));

        pack_reader reader = fixture.open_pack();
        CHECK(reader.find(fixture.top) != nullptr);
        CHECK(reader.find(fixture.mid) != nullptr);
        CHECK(reader.find(fixture.leaf) != nullptr);
        CHECK(reader.find(fixture.alone) == nullptr);
        CHECK(reader.content_hash() == report.value().contentHash);
        CHECK(reader.name_of(*reader.find(fixture.top)) == "assets://top.ta");
        CHECK(reader.dependencies_of(*reader.find(fixture.mid)).size() == 1);
        CHECK(fixture.cooker.last_report().assetCount == 3);
    }

    TEST_CASE("asset_cooker - stale blobs are imported during the cook") {
        cook_fixture fixture = {};
        CHECK(fixture.pipeline.database->stale_ids().size() == 4);
        CHECK_FALSE(fixture.pipeline.cache().contains(fixture.leaf));
        core::result<cook_report> report = fixture.cooker.cook(fixture.settings_for({fixture.mid}));
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().assetCount == 2);
        CHECK(fixture.pipeline.cache().contains(fixture.leaf));
        CHECK(fixture.pipeline.cache().contains(fixture.mid));
        CHECK_FALSE(fixture.pipeline.cache().contains(fixture.alone));
    }

    TEST_CASE("asset_cooker - alwaysInclude and includeAll widen the set") {
        cook_fixture fixture = {};
        cook_settings settings = fixture.settings_for({fixture.leaf});
        settings.alwaysInclude = {fixture.alone};
        core::result<cook_report> report = fixture.cooker.cook(settings);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().assetCount == 2);
        pack_reader reader = fixture.open_pack();
        CHECK(reader.find(fixture.alone) != nullptr);
        CHECK(reader.find(fixture.mid) == nullptr);

        cook_settings all = fixture.settings_for({});
        all.includeAll = true;
        all.outputDirectory = "export_all";
        core::result<cook_report> everything = fixture.cooker.cook(all);
        CONJURE_REQUIRE_OK(everything);
        CHECK(everything.value().assetCount == 4);
        CHECK(fixture.open_pack("export_all").toc().size() == 4);
    }

    TEST_CASE("asset_cooker - engine assets are always roots") {
        cook_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.pipeline.fileSystem->write_file("engine/builtin.ta", bytes_of("builtin")));
        CONJURE_REQUIRE_OK(fixture.pipeline.database->scan());
        const asset_id builtin = fixture.pipeline.database->find_by_path("engine://builtin.ta").value();
        core::result<cook_report> report = fixture.cooker.cook(fixture.settings_for({fixture.leaf}));
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().assetCount == 2);
        pack_reader reader = fixture.open_pack();
        CHECK(reader.find(builtin) != nullptr);
        CHECK(reader.name_of(*reader.find(builtin)) == "engine://builtin.ta");
    }

    TEST_CASE("asset_cooker - starting content adds no bytes to an empty game, even with includeAll") {
        pipeline_fixture pipeline = {};
        asset_cooker cooker(*pipeline.database, pipeline.cache(), *pipeline.fileSystem, pipeline.jobs);
        cook_settings settings = {};
        settings.outputDirectory = "before";
        SUBCASE("the ordinary closure") {}
        SUBCASE("everything in the project") {
            settings.includeAll = true;
        }
        const auto before = cooker.cook(settings);
        CONJURE_REQUIRE_OK(before);
        REQUIRE(before->assetCount == 0);
        auto &files = *pipeline.fileSystem;
        CONJURE_REQUIRE_OK(files.write_file("engine/shapes/cube.ta", bytes_of("cube")));
        CONJURE_REQUIRE_OK(files.write_file("engine/skies/day.ta", bytes_of("day")));
        settings.outputDirectory = "after";
        const auto after = cooker.cook(settings);
        CONJURE_REQUIRE_OK(after);
        REQUIRE(pipeline.database->find_by_path("engine://shapes/cube.ta").has_value());
        REQUIRE(pipeline.database->find_by_path("engine://skies/day.ta").has_value());
        CHECK(after->assetCount == 0);
        CHECK(after->packBytes == before->packBytes);
        const auto original = files.read_file("before/content.cpak");
        const auto packed = files.read_file("after/content.cpak");
        CONJURE_REQUIRE_OK(original);
        CONJURE_REQUIRE_OK(packed);
        CHECK(original.value() == packed.value());
    }

    TEST_CASE("asset_cooker - a dependency or an explicit request reaches the engine shape library") {
        referenced_fixture fixture = {};
        const auto cube = fixture.write_engine("shapes/cube.ta", "mesh");
        const auto sky = fixture.write_engine("skies/day.ta", "sky");
        const auto unused = fixture.write_engine("shapes/plane.ta", "unused");
        const auto nearby = fixture.write_engine("shapes-old/other.ta", "builtin");
        fixture.pipeline.write_source("shapes/game.ta", "dep-path engine://shapes/cube.ta\nobject");
        fixture.scan();
        const auto game = fixture.pipeline.id_of("shapes/game.ta");
        auto settings = fixture.settings_for({game});
        SUBCASE("explicit root") {
            settings.roots.push_back(fixture.id_at(sky));
        }
        SUBCASE("prefix") {
            settings.rootPrefixes = {"engine://skies/"};
        }
        SUBCASE("always include") {
            settings.includeAll = true;
            settings.roots.clear();
            settings.alwaysInclude = {fixture.id_at(sky)};
        }
        CONJURE_REQUIRE_OK(fixture.cooker.cook(settings));
        auto reader = fixture.open_pack();
        CHECK(reader.find(game) != nullptr);
        CHECK(reader.find(fixture.id_at(nearby)) != nullptr);
        CHECK(reader.find(fixture.id_at(cube)) != nullptr);
        CHECK(reader.find(fixture.id_at(sky)) != nullptr);
        CHECK(reader.find(fixture.id_at(unused)) == nullptr);
    }

    TEST_CASE("asset_cooker - an unreadable engine shape fails only when needed") {
        referenced_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        const auto broken = fixture.write_engine("shapes/broken.xyz", "no importer");
        fixture.scan();
        CONJURE_REQUIRE_OK(fixture.cooker.cook(fixture.settings_for({fixture.leaf})));
        auto settings = fixture.settings_for({fixture.id_at(broken)});
        settings.outputDirectory = "needed";
        CONJURE_CHECK_ERROR(fixture.cooker.cook(settings), assets_error::IMPORT_FAILED);
        CHECK_FALSE(fixture.pipeline.fileSystem->exists("needed/content.cpak"));
    }

    TEST_CASE("asset_cooker - EXCLUDE_FROM_PACK types are left out") {
        pipeline_fixture pipeline(0, asset_type_flags::EXCLUDE_FROM_PACK);
        asset_cooker cooker(*pipeline.database, pipeline.cache(), *pipeline.fileSystem, pipeline.jobs);
        pipeline.write_source("script.ta", "script");
        CONJURE_REQUIRE_OK(pipeline.database->scan());
        cook_settings settings = {};
        settings.outputDirectory = "export";
        settings.includeAll = true;
        core::result<cook_report> report = cooker.cook(settings);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().assetCount == 0);
        pack_reader reader = {};
        CONJURE_REQUIRE_OK(reader.open(*pipeline.fileSystem, "export/content.cpak"));
        CHECK(reader.toc().empty());
    }

    TEST_CASE("regression - A9-6 a cook re-imports a member whose cached payload is corrupt") {
        cook_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        fixture.pipeline.scan_and_import();
        damage_cached_payload(fixture.pipeline, fixture.leaf);
        CONJURE_REQUIRE_OK(fixture.pipeline.database->scan());
        REQUIRE(fixture.pipeline.database->stale_ids().empty());   // the header is whole: no scan finds this

        core::result<cook_report> report = fixture.cooker.cook(fixture.settings_for({fixture.mid}));
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().assetCount == 2);
        pack_reader reader = fixture.open_pack();
        const pack_toc_entry *packed = reader.find(fixture.leaf);
        REQUIRE(packed != nullptr);
        core::result<cooked_blob> fromPack = reader.read(*packed);
        CONJURE_REQUIRE_OK(fromPack);
        CHECK(text_of(fromPack.value().payload) == "leaf");
        CONJURE_CHECK_OK(fixture.pipeline.cache().read(fixture.leaf));   // the cached file is whole again
        CHECK(logs.contains(core::log_level::WARN, "cook: importing the source of"));
    }

    TEST_CASE("regression - A9-6 a cook re-imports a member whose cached file went missing after the scan") {
        cook_fixture fixture = {};
        fixture.pipeline.scan_and_import();
        // The cook asks extendRoots once per complete closure, right before it reads the cached files: the
        // first time before anything is found missing, the second time after the import that puts it back.
        u32 asked = 0;
        bool removed = false;   // required after the cook: engine code runs the callback, which must not throw
        cook_settings settings = fixture.settings_for({fixture.mid});
        settings.extendRoots = [&](std::span<const asset_id>) {
            if (++asked == 1) {
                const std::string path = fixture.pipeline.cache().blob_path(fixture.leaf);
                removed = fixture.pipeline.fileSystem->remove(path).has_value();
            }
            return std::vector<asset_id>{};
        };
        core::result<cook_report> report = fixture.cooker.cook(settings);
        REQUIRE(removed);
        CONJURE_REQUIRE_OK(report);
        CHECK(asked == 2);
        CHECK(report.value().assetCount == 2);
        CHECK(fixture.open_pack().find(fixture.leaf) != nullptr);
        CONJURE_CHECK_OK(fixture.pipeline.cache().read(fixture.leaf));
    }

    TEST_CASE("regression - A9-6 a member whose cached file is damaged again after its import fails the cook") {
        cook_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        fixture.pipeline.scan_and_import();
        damage_cached_payload(fixture.pipeline, fixture.leaf);
        // The second time extendRoots is asked, the import that repaired the file has run. The disk gives bad
        // bytes again, that once.
        u32 asked = 0;
        bool damaged = false;   // required after the cook: engine code runs the callback, which must not throw
        cook_settings settings = fixture.settings_for({fixture.mid});
        settings.extendRoots = [&](std::span<const asset_id>) {
            if (++asked == 2) {
                damaged = try_damage_cached_payload(fixture.pipeline, fixture.leaf);
            }
            return std::vector<asset_id>{};
        };
        core::result<cook_report> report = fixture.cooker.cook(settings);
        REQUIRE(damaged);
        CONJURE_CHECK_ERROR(report, assets_error::IMPORT_FAILED);
        CHECK(asked == 2);   // each source is imported once per cook: the cook ends here instead of trying again
        const cook_report &last = fixture.cooker.last_report();
        REQUIRE(last.failures.size() == 1);
        CHECK(last.failures[0].id == fixture.leaf);
        CHECK(last.failures[0].assetPath == "assets://leaf.ta");
        CHECK(last.failures[0].message.find("payload hash") != std::string::npos);
        CHECK_FALSE(fixture.pipeline.fileSystem->exists("export/content.cpak"));
    }

    TEST_CASE("asset_cooker - one failing asset writes nothing and lists every failure") {
        cook_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        fixture.pipeline.write_source("broken.ta", "fail\nx");
        fixture.pipeline.write_source("orphan.xyz", "no importer");
        CONJURE_REQUIRE_OK(fixture.pipeline.database->scan());
        cook_settings settings = fixture.settings_for({});
        settings.includeAll = true;
        core::result<cook_report> report = fixture.cooker.cook(settings);
        CONJURE_CHECK_ERROR(report, assets_error::IMPORT_FAILED);
        CHECK_FALSE(fixture.pipeline.fileSystem->exists("export/content.cpak"));
        CHECK_FALSE(fixture.pipeline.fileSystem->exists("export/manifest.json"));
        CHECK_FALSE(fixture.pipeline.fileSystem->exists("export"));

        // The stray orphan.xyz nothing names or references is a warning, not a failure (F021).
        const cook_report &last = fixture.cooker.last_report();
        REQUIRE(last.failures.size() == 1);
        CHECK(last.failures[0].assetPath == "assets://broken.ta");
        CHECK(has_warning(last, "'assets://orphan.xyz' skipped: record is NO_IMPORTER"));
        CHECK(last.assetCount == 0);
        CHECK(logs.count(core::log_level::ERR) >= 1);

        // The good assets were still imported, so a cook of only them succeeds afterwards.
        core::result<cook_report> partial = fixture.cooker.cook(fixture.settings_for({fixture.top}));
        CONJURE_REQUIRE_OK(partial);
        CHECK(partial.value().assetCount == 3);
    }

    TEST_CASE("asset_cooker - includeAll skips unnamed NO_IMPORTER and MISSING_SOURCE records with a warning") {
        cook_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        fixture.pipeline.write_source("orphan.xyz", "no importer");
        CONJURE_REQUIRE_OK(fixture.pipeline.fileSystem->remove("assets/alone.ta"));
        CONJURE_REQUIRE_OK(fixture.pipeline.fileSystem->remove("assets/alone.ta.meta"));
        cook_settings settings = fixture.settings_for({});
        settings.includeAll = true;
        core::result<cook_report> report = fixture.cooker.cook(settings);
        CONJURE_REQUIRE_OK(report);
        const std::optional<asset_record> alone = fixture.pipeline.database->find(fixture.alone);
        REQUIRE(alone.has_value());
        CHECK(alone->status == asset_record_status::MISSING_SOURCE);

        CHECK(report.value().failures.empty());
        CHECK(report.value().assetCount == 3);
        CHECK(report.value().warnings.size() == 2);
        CHECK(has_warning(report.value(), "'assets://alone.ta' skipped: record is MISSING_SOURCE"));
        CHECK(has_warning(report.value(), "'assets://orphan.xyz' skipped: record is NO_IMPORTER"));
        // The export logs the warnings of the report, each once: one of the cooker's own would be there twice.
        CHECK_FALSE(logs.contains(core::log_level::WARN, "' skipped"));
        pack_reader reader = fixture.open_pack();
        CHECK(reader.toc().size() == 3);
        CHECK(reader.find(fixture.top) != nullptr);
        CHECK(reader.find(fixture.alone) == nullptr);
    }

    TEST_CASE("regression - code sweep F311 an includeAll cook leaves a glTF-style .bin buffer out of the pack") {
        // The shape of a .gltf with an external buffer: robot.ta reads robot.bin as a side file. With the binary
        // importer registered, a .bin it claimed was imported again and packed as a binary asset of its own; now
        // no importer claims it, so the cook skips it like any other NO_IMPORTER stray and still succeeds.
        cook_fixture fixture(0, false);
        CONJURE_REQUIRE_OK(register_binary_asset_type(fixture.pipeline.manager->types(), &fixture.pipeline.importers));
        CONJURE_REQUIRE_OK(fixture.pipeline.fileSystem->write_file("assets/models/robot.bin", bytes_of("buffer")));
        fixture.pipeline.write_source("models/robot.ta", "side robot.bin\nrobot");
        fixture.scan();
        cook_settings settings = fixture.settings_for({});
        settings.includeAll = true;
        core::result<cook_report> report = fixture.cooker.cook(settings);
        CONJURE_REQUIRE_OK(report);

        const asset_id robot = fixture.pipeline.id_of("models/robot.ta");
        const asset_id buffer = fixture.pipeline.id_of("models/robot.bin");
        REQUIRE(fixture.pipeline.database->find(buffer).has_value());
        CHECK(fixture.pipeline.database->find(buffer)->status == asset_record_status::NO_IMPORTER);
        CHECK(report.value().failures.empty());
        const std::vector<std::string> expectedWarnings = {
          "'assets://models/robot.bin' skipped: record is NO_IMPORTER"
        };
        CHECK(report.value().warnings == expectedWarnings);
        CHECK(report.value().assetCount == 5);
        pack_reader reader = fixture.open_pack();
        CHECK(reader.find(robot) != nullptr);
        CHECK(reader.find(buffer) == nullptr);
    }

    TEST_CASE("asset_cooker - includeAll still fails on a stray that roots or alwaysInclude name") {
        cook_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        fixture.pipeline.write_source("orphan.xyz", "no importer");
        CONJURE_REQUIRE_OK(fixture.pipeline.database->scan());
        const asset_id orphan = fixture.pipeline.id_of("orphan.xyz");
        cook_settings settings = fixture.settings_for({});
        settings.includeAll = true;
        SUBCASE("a root") {
            settings.roots = {orphan};
        }
        SUBCASE("alwaysInclude") {
            settings.alwaysInclude = {orphan};
        }

        CONJURE_CHECK_ERROR(fixture.cooker.cook(settings), assets_error::IMPORT_FAILED);
        const cook_report &last = fixture.cooker.last_report();
        REQUIRE(last.failures.size() == 1);
        CHECK(last.failures[0].id == orphan);
        CHECK(last.failures[0].message == UNREADABLE_KIND);
        CHECK(last.warnings.empty());
        CHECK_FALSE(fixture.pipeline.fileSystem->exists("export"));
    }

    TEST_CASE("asset_cooker - includeAll still fails on a deleted source a cooked asset depends on") {
        cook_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        CONJURE_REQUIRE_OK(fixture.cooker.cook(fixture.settings_for({fixture.top})));

        // 'top' stays up to date, so the closure still follows its recorded dependency on 'mid'.
        CONJURE_REQUIRE_OK(fixture.pipeline.fileSystem->remove("assets/mid.ta"));
        CONJURE_REQUIRE_OK(fixture.pipeline.fileSystem->remove("assets/mid.ta.meta"));
        cook_settings settings = fixture.settings_for({});
        settings.includeAll = true;
        settings.outputDirectory = "export_all";
        CONJURE_CHECK_ERROR(fixture.cooker.cook(settings), assets_error::IMPORT_FAILED);
        const cook_report &last = fixture.cooker.last_report();
        REQUIRE(last.failures.size() == 1);
        CHECK(last.failures[0].id == fixture.mid);
        CHECK(last.failures[0].message == "its file is gone: put it back, or take it out of what names it");
        CHECK(last.warnings.empty());
        CHECK_FALSE(fixture.pipeline.fileSystem->exists("export_all"));
    }

    TEST_CASE("asset_cooker - a dependency cycle fails the cook, naming the loop and what to change") {
        cook_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        std::string_view loop = {};
        usize expected = 2;
        asset_id root = {};
        SUBCASE("two assets that name each other") {
            fixture.pipeline.write_source("one.ta", "dep-path two.ta\none");
            fixture.pipeline.write_source("two.ta", "dep-path one.ta\ntwo");
            loop = "'assets://one.ta' -> 'assets://two.ta' -> 'assets://one.ta'";
        }
        SUBCASE("the shortest way back is the one shown") {
            fixture.pipeline.write_source("one.ta", "dep-path three.ta\ndep-path two.ta\none");
            fixture.pipeline.write_source("three.ta", "dep-path two.ta\nthree");
            fixture.pipeline.write_source("two.ta", "dep-path one.ta\ntwo");
            loop = "'assets://one.ta' -> 'assets://two.ta' -> 'assets://one.ta'";
            expected = 3;
        }
        CONJURE_REQUIRE_OK(fixture.pipeline.database->scan());
        root = fixture.pipeline.id_of("one.ta");

        CONJURE_CHECK_ERROR(fixture.cooker.cook(fixture.settings_for({root})), assets_error::IMPORT_FAILED);
        const cook_report &last = fixture.cooker.last_report();
        CHECK(last.failures.size() == expected);
        const auto failure = std::find_if(last.failures.begin(), last.failures.end(), [&root](
          const cook_failure &entry
        ) {
            return entry.id == root;
        });
        REQUIRE(failure != last.failures.end());
        const std::string message = std::format(
          "it leads back to itself ({}), so it can never load: take one asset of the loop out of the list that names "
          "it, such as a font's 'fallback'",
          loop
        );
        CHECK(failure->message == message);
        // The log has it too.
        CHECK(logs.contains(conjure::core::log_level::ERR, message));
        CHECK_FALSE(fixture.pipeline.fileSystem->exists("export"));
    }

    TEST_CASE("asset_cooker - an asset whose file is there under another id is not called gone") {
        cook_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        fixture.pipeline.write_source("user.ta", std::format("dep {}\nuser", fixture.leaf));
        CONJURE_REQUIRE_OK(fixture.pipeline.database->scan());
        const asset_id user = fixture.pipeline.id_of("user.ta");
        CONJURE_REQUIRE_OK(fixture.cooker.cook(fixture.settings_for({user})));
        SUBCASE("its .meta was deleted") {
            CONJURE_REQUIRE_OK(fixture.pipeline.fileSystem->remove("assets/leaf.ta.meta"));
        }
        SUBCASE("its .meta is damaged") {
            CONJURE_REQUIRE_OK(
              fixture.pipeline.fileSystem->write_file("assets/leaf.ta.meta", bytes_of("<<<<<<< a merge left open"))
            );
        }
        cook_settings settings = fixture.settings_for({user});
        settings.outputDirectory = "export_again";
        CONJURE_CHECK_ERROR(fixture.cooker.cook(settings), assets_error::IMPORT_FAILED);
        const cook_report &last = fixture.cooker.last_report();
        REQUIRE(last.failures.size() == 1);
        CHECK(last.failures[0].id == fixture.leaf);
        CHECK(
          last.failures[0].message
          == "its file has another id now, since its .meta was lost or cannot be read: put the old .meta back, or "
             "choose the file again in what names it"
        );
        CHECK_FALSE(fixture.pipeline.fileSystem->exists("export_again"));
    }

    TEST_CASE("asset_cooker - a file whose .meta has another asset's id fails the cook, naming that asset") {
        cook_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        // A file copied in the file manager together with its .meta.
        const auto meta = fixture.pipeline.fileSystem->read_text_file("assets/leaf.ta.meta");
        CONJURE_REQUIRE_OK(meta);
        CONJURE_REQUIRE_OK(fixture.pipeline.fileSystem->write_file("assets/copy.ta", bytes_of("copy")));
        CONJURE_REQUIRE_OK(fixture.pipeline.fileSystem->write_file("assets/copy.ta.meta", bytes_of(meta.value())));
        cook_settings settings = fixture.settings_for({});
        settings.includeAll = true;
        CONJURE_CHECK_ERROR(fixture.cooker.cook(settings), assets_error::IMPORT_FAILED);
        const cook_report &last = fixture.cooker.last_report();
        REQUIRE(last.failures.size() == 1);
        CHECK(last.failures[0].assetPath == "assets://copy.ta");
        CHECK(
          last.failures[0].message
          == "its .meta file has the id of 'assets://leaf.ta': delete the .meta to give this file an id of its own"
        );
        CHECK_FALSE(fixture.pipeline.fileSystem->exists("export"));
    }

    TEST_CASE("asset_cooker - invalid settings and unknown roots fail before anything is written") {
        cook_fixture fixture = {};
        cook_settings empty = {};
        CONJURE_CHECK_ERROR(fixture.cooker.cook(empty), core::error_code::INVALID_ARGUMENT);
        CONJURE_CHECK_ERROR(fixture.cooker.cook(fixture.settings_for({test_id(99)})), assets_error::NOT_FOUND);
        CHECK_FALSE(fixture.pipeline.fileSystem->exists("export"));
    }

    TEST_CASE("asset_cooker - the manifest matches the TOC") {
        cook_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.cooker.cook(fixture.settings_for({fixture.top})));
        pack_reader reader = fixture.open_pack();
        core::result<std::string> manifestText = fixture.pipeline.fileSystem->read_text_file("export/manifest.json");
        CONJURE_REQUIRE_OK(manifestText);
        core::result<core::json::document> manifest = core::json::document::parse(manifestText.value());
        CONJURE_REQUIRE_OK(manifest);
        const core::json::value entries = manifest.value().root();
        REQUIRE(entries.size() == reader.toc().size());
        usize index = 0;
        for (const core::json::value entry : entries) {
            const pack_toc_entry &tocEntry = reader.toc()[index];
            CHECK(entry["uuid"].as_string() == tocEntry.id.to_string());
            CHECK(entry["name"].as_string() == reader.name_of(tocEntry));
            CHECK(entry["size"].as_u64() == tocEntry.blobSize);
            CHECK(entry["dependencies"].size() == tocEntry.dependencyCount);
            ++index;
        }
        cook_settings noManifest = fixture.settings_for({fixture.top});
        noManifest.outputDirectory = "export2";
        noManifest.writeManifest = false;
        CONJURE_REQUIRE_OK(fixture.cooker.cook(noManifest));
        CHECK(fixture.pipeline.fileSystem->exists("export2/content.cpak"));
        CHECK_FALSE(fixture.pipeline.fileSystem->exists("export2/manifest.json"));
    }

    TEST_CASE("asset_cooker - two cooks of the same content are byte-identical") {
        for (const u32 workers : {0u, 4u}) {
            CAPTURE(workers);
            cook_fixture first(workers);
            cook_fixture second(workers, false);
            // Share the metas so both projects use the same uuids.
            share_metas(first.pipeline, second.pipeline);
            second.scan();
            CHECK(second.leaf == first.leaf);
            cook_settings settings = {};
            settings.outputDirectory = "export";
            settings.includeAll = true;

            core::result<cook_report> a = first.cooker.cook(settings);
            core::result<cook_report> b = second.cooker.cook(settings);
            CONJURE_REQUIRE_OK(a);
            CONJURE_REQUIRE_OK(b);
            CHECK(a.value().contentHash == b.value().contentHash);
            const auto same_file = [&first, &second](std::string_view path) {
                const std::vector<std::byte> left = first.pipeline.fileSystem->read_file(path).value();
                const std::vector<std::byte> right = second.pipeline.fileSystem->read_file(path).value();
                return left == right;
            };
            CHECK(same_file("export/content.cpak"));
            CHECK(same_file("export/manifest.json"));

            // Cooking the same project again, after an import of everything, is identical too.
            core::result<cook_report> again = first.cooker.cook(settings);
            CONJURE_REQUIRE_OK(again);
            CHECK(again.value().contentHash == a.value().contentHash);
            CHECK(same_file("export/content.cpak"));
        }
    }

    TEST_CASE("regression - a dependency swapped for a never-imported asset is imported during the cook") {
        pipeline_fixture pipeline = {};
        asset_cooker cooker(*pipeline.database, pipeline.cache(), *pipeline.fileSystem, pipeline.jobs);
        pipeline.write_source("leaf.ta", "leaf");
        pipeline.write_source("other.ta", "other");
        pipeline.write_source("top.ta", "dep-path leaf.ta\ntop");
        CONJURE_REQUIRE_OK(pipeline.database->scan());
        const asset_id leaf = pipeline.id_of("leaf.ta");
        const asset_id other = pipeline.id_of("other.ta");
        const asset_id top = pipeline.id_of("top.ta");
        CONJURE_REQUIRE_OK(pipeline.database->import(std::vector<asset_id>{top, leaf}, pipeline.jobs));

        // The closure keeps its size (two members) while 'other' replaces 'leaf'.
        pipeline.write_source("top.ta", "dep-path other.ta\ntop");
        cook_settings settings = {};
        settings.outputDirectory = "export";
        settings.roots = {top};
        core::result<cook_report> report = cooker.cook(settings);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().failures.empty());
        CHECK(report.value().assetCount == 2);
        pack_reader reader = {};
        CONJURE_REQUIRE_OK(reader.open(*pipeline.fileSystem, "export/content.cpak"));
        CHECK(reader.find(top) != nullptr);
        CHECK(reader.find(other) != nullptr);
        CHECK(reader.find(leaf) == nullptr);
    }

    TEST_CASE("regression - a dependency deleted and replaced before a cook does not fail it") {
        pipeline_fixture pipeline = {};
        conjure::testing::log_capture logs = {};
        asset_cooker cooker(*pipeline.database, pipeline.cache(), *pipeline.fileSystem, pipeline.jobs);
        pipeline.write_source("leaf.ta", "leaf");
        pipeline.write_source("other.ta", "other");
        pipeline.write_source("top.ta", "dep-path leaf.ta\ntop");
        CONJURE_REQUIRE_OK(pipeline.database->scan());
        const asset_id leaf = pipeline.id_of("leaf.ta");
        const asset_id other = pipeline.id_of("other.ta");
        const asset_id top = pipeline.id_of("top.ta");
        CONJURE_REQUIRE_OK(pipeline.database->import(std::vector<asset_id>{top, leaf}, pipeline.jobs));

        // The first pass still closes over the old graph, where 'leaf' is now MISSING_SOURCE.
        CONJURE_REQUIRE_OK(pipeline.fileSystem->remove("assets/leaf.ta"));
        CONJURE_REQUIRE_OK(pipeline.fileSystem->remove("assets/leaf.ta.meta"));
        pipeline.write_source("top.ta", "dep-path other.ta\ntop");
        cook_settings settings = {};
        settings.outputDirectory = "export";
        settings.roots = {top};
        core::result<cook_report> report = cooker.cook(settings);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().failures.empty());
        CHECK(report.value().assetCount == 2);
        CHECK(pipeline.database->find(leaf)->status == asset_record_status::MISSING_SOURCE);
        pack_reader reader = {};
        CONJURE_REQUIRE_OK(reader.open(*pipeline.fileSystem, "export/content.cpak"));
        CHECK(reader.find(other) != nullptr);
        CHECK(reader.find(leaf) == nullptr);
    }

    TEST_CASE("asset_cooker - identical payloads are stored once in the pack") {
        cook_fixture fixture = {};
        fixture.pipeline.write_source("copy1.ta", "same bytes");
        fixture.pipeline.write_source("copy2.ta", "same bytes");
        CONJURE_REQUIRE_OK(fixture.pipeline.database->scan());
        cook_settings settings = fixture.settings_for(
          {fixture.pipeline.id_of("copy1.ta"), fixture.pipeline.id_of("copy2.ta")}
        );
        core::result<cook_report> report = fixture.cooker.cook(settings);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().assetCount == 2);
        CHECK(report.value().duplicatesRemoved == 1);
    }

    TEST_CASE("asset_cooker - a COOK_WHEN_REFERENCED engine asset is cooked only when the closure reaches it") {
        referenced_fixture fixture = {};
        const std::string used = fixture.write_engine("fonts/used.cwr", "used");
        const std::string unused = fixture.write_engine("fonts/unused.cwr", "unused");
        const std::string builtin = fixture.write_engine("builtin.ta", "builtin");
        fixture.pipeline.write_source("label.ta", "dep-path engine://fonts/used.cwr\nlabel");
        fixture.scan();
        const asset_id label = fixture.pipeline.id_of("label.ta");

        core::result<cook_report> report = fixture.cooker.cook(fixture.settings_for({label}));
        CONJURE_REQUIRE_OK(report);
        pack_reader reader = fixture.open_pack();
        CHECK(reader.find(label) != nullptr);
        CHECK(reader.find(fixture.id_at(used)) != nullptr);
        CHECK(reader.find(fixture.id_at(unused)) == nullptr);
        // Engine content of every other type keeps its rule: always a root.
        CHECK(reader.find(fixture.id_at(builtin)) != nullptr);
        CHECK(report.value().assetCount == 3);

        // Named as a root or in alwaysInclude, an unreached one is cooked.
        cook_settings named = fixture.settings_for({fixture.leaf});
        named.alwaysInclude = {fixture.id_at(unused)};
        named.outputDirectory = "export_named";
        CONJURE_REQUIRE_OK(fixture.cooker.cook(named));
        pack_reader namedReader = fixture.open_pack("export_named");
        CHECK(namedReader.find(fixture.id_at(unused)) != nullptr);
        CHECK(namedReader.find(fixture.id_at(used)) == nullptr);

        cook_settings root = fixture.settings_for({fixture.id_at(unused)});
        root.outputDirectory = "export_root";
        CONJURE_REQUIRE_OK(fixture.cooker.cook(root));
        pack_reader rootReader = fixture.open_pack("export_root");
        CHECK(rootReader.find(fixture.id_at(unused)) != nullptr);
        CHECK(rootReader.find(fixture.id_at(used)) == nullptr);
    }

    TEST_CASE("asset_cooker - an engine record no importer handles still fails the cook as a root") {
        referenced_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        const std::string stray = fixture.write_engine("notes/readme.xyz", "no importer");
        fixture.scan();
        const asset_id strayId = fixture.id_at(stray);
        REQUIRE(fixture.pipeline.database->find(strayId)->status == asset_record_status::NO_IMPORTER);

        CONJURE_CHECK_ERROR(fixture.cooker.cook(fixture.settings_for({fixture.leaf})), assets_error::IMPORT_FAILED);
        const cook_report &last = fixture.cooker.last_report();
        REQUIRE(last.failures.size() == 1);
        CHECK(last.failures[0].id == strayId);
        CHECK(last.failures[0].assetPath == stray);
        CHECK(last.failures[0].message == UNREADABLE_KIND);
        CHECK_FALSE(fixture.pipeline.fileSystem->exists("export"));
    }

    TEST_CASE("asset_cooker - a COOK_WHEN_REFERENCED engine asset whose import fails is a warning until reached") {
        referenced_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        const std::string font = fixture.write_engine("fonts/font.cwr", "font");
        fixture.pipeline.write_source("hud.ta", "dep-path engine://fonts/font.cwr\nhud");
        fixture.scan();
        const asset_id fontId = fixture.id_at(font);
        const asset_id hud = fixture.pipeline.id_of("hud.ta");
        // One cook that reaches the font imports it, so its type is known from then on.
        CONJURE_REQUIRE_OK(fixture.cooker.cook(fixture.settings_for({hud})));

        // The source breaks: the next cook imports it again (stale), the import fails and nothing reaches it.
        CONJURE_REQUIRE_OK(fixture.pipeline.fileSystem->write_file("engine/fonts/font.cwr", bytes_of("broken font")));
        fixture.scan();
        cook_settings unreached = fixture.settings_for({fixture.leaf});
        unreached.outputDirectory = "export_unreached";
        core::result<cook_report> report = fixture.cooker.cook(unreached);
        CONJURE_REQUIRE_OK(report);
        CHECK(fixture.pipeline.database->find(fontId)->status == asset_record_status::IMPORT_FAILED);
        CHECK(fixture.open_pack("export_unreached").find(fontId) == nullptr);
        REQUIRE(report.value().warnings.size() == 1);
        CHECK(report.value().warnings[0].starts_with("'" + font + "' not cooked: nothing reaches it and its import"));
        CHECK(report.value().warnings[0].find("the source is broken") != std::string::npos);
        // The export logs the warnings of the report, each once: one of the cooker's own would be there twice.
        CHECK_FALSE(logs.contains(core::log_level::WARN, "'" + font + "' not cooked"));

        // A root that depends on it fails the cook with the importer's message.
        cook_settings reached = fixture.settings_for({hud});
        reached.outputDirectory = "export_reached";
        CONJURE_CHECK_ERROR(fixture.cooker.cook(reached), assets_error::IMPORT_FAILED);
        const cook_report &last = fixture.cooker.last_report();
        REQUIRE(last.failures.size() == 1);
        CHECK(last.failures[0].id == fontId);
        CHECK(last.failures[0].message.find("the source is broken") != std::string::npos);
        CHECK_FALSE(fixture.pipeline.fileSystem->exists("export_reached"));
    }

    TEST_CASE("asset_cooker - an includeAll cook cooks no COOK_WHEN_REFERENCED record that nothing reaches") {
        // An export without a startup scene and an engine font that nothing uses: the font is not cooked, from the
        // engine mount or the project.
        referenced_fixture fixture = {};
        const std::string engineFont = fixture.write_engine("fonts/inter/inter.cwr", "engine font");
        fixture.pipeline.write_source("fonts/project.cwr", "project font");
        fixture.pipeline.write_source("fonts/reached.cwr", "reached font");
        fixture.pipeline.write_source("hud.ta", "dep-path fonts/reached.cwr\nhud");
        fixture.scan();
        const asset_id projectFont = fixture.pipeline.id_of("fonts/project.cwr");
        const asset_id reachedFont = fixture.pipeline.id_of("fonts/reached.cwr");

        cook_settings all = fixture.settings_for({});
        all.includeAll = true;
        core::result<cook_report> report = fixture.cooker.cook(all);
        CONJURE_REQUIRE_OK(report);
        pack_reader reader = fixture.open_pack();
        CHECK(reader.find(fixture.id_at(engineFont)) == nullptr);
        CHECK(reader.find(projectFont) == nullptr);
        CHECK(reader.find(reachedFont) != nullptr);
        CHECK(reader.find(fixture.alone) != nullptr);
        CHECK(report.value().assetCount == 6);     // the four .ta of the fixture, hud.ta and the reached font

        // A named one is cooked under includeAll too.
        cook_settings named = all;
        named.alwaysInclude = {projectFont};
        named.outputDirectory = "export_named";
        CONJURE_REQUIRE_OK(fixture.cooker.cook(named));
        CHECK(fixture.open_pack("export_named").find(projectFont) != nullptr);
    }

    TEST_CASE("asset_cooker - extendRoots adds roots to a stable closure until it names nothing new") {
        referenced_fixture fixture = {};
        const std::string font = fixture.write_engine("fonts/default.cwr", "default font");
        fixture.scan();
        const asset_id fontId = fixture.id_at(font);

        std::vector<std::vector<asset_id>> closures = {};
        cook_settings settings = fixture.settings_for({fixture.top});
        settings.extendRoots = [&](std::span<const asset_id> closure) {
            closures.emplace_back(closure.begin(), closure.end());
            // The font and a stale asset the cook has not imported yet; the same answer every time.
            return std::vector<asset_id>{fontId, fixture.alone};
        };
        CHECK_FALSE(fixture.pipeline.cache().contains(fixture.alone));
        core::result<cook_report> report = fixture.cooker.cook(settings);
        CONJURE_REQUIRE_OK(report);

        // Called with the closure of the roots, then with the closure of the extended roots, which names nothing
        // new, so the cook ends there.
        REQUIRE(closures.size() == 2);
        std::vector<asset_id> first = {fixture.leaf, fixture.mid, fixture.top};
        std::sort(first.begin(), first.end());
        CHECK(closures[0] == first);
        std::vector<asset_id> second = {fixture.leaf, fixture.mid, fixture.top, fontId, fixture.alone};
        std::sort(second.begin(), second.end());
        CHECK(closures[1] == second);

        CHECK(fixture.pipeline.cache().contains(fixture.alone));
        pack_reader reader = fixture.open_pack();
        CHECK(reader.find(fontId) != nullptr);
        CHECK(reader.find(fixture.alone) != nullptr);
        CHECK(report.value().assetCount == 5);
    }

    TEST_CASE("asset_cooker - extendRoots naming an unknown asset fails the cook and writes nothing") {
        referenced_fixture fixture = {};
        fixture.scan();
        cook_settings settings = fixture.settings_for({fixture.leaf});
        settings.extendRoots = [](std::span<const asset_id>) {
            return std::vector<asset_id>{test_id(999)};
        };
        CHECK_FALSE(fixture.cooker.cook(settings).has_value());
        CHECK_FALSE(fixture.cooker.last_report().failures.empty());
        CHECK_FALSE(fixture.pipeline.fileSystem->exists("export"));
    }

    TEST_CASE("asset_cooker - extendRoots returning an error fails the cook with it and writes nothing") {
        referenced_fixture fixture = {};
        fixture.scan();
        cook_settings settings = fixture.settings_for({fixture.top});
        u32 calls = 0;
        settings.extendRoots = [&calls](std::span<const asset_id>) -> core::result<std::vector<asset_id>> {
            ++calls;
            return core::error(core::error_code::INVALID_ARGUMENT, "the content names no font");
        };
        const core::result<cook_report> cooked = fixture.cooker.cook(settings);
        CONJURE_CHECK_ERROR(cooked, core::error_code::INVALID_ARGUMENT);
        CHECK(cooked.get_error().message() == "the content names no font");
        CHECK(calls == 1);
        REQUIRE(fixture.cooker.last_report().failures.size() == 1);
        CHECK(fixture.cooker.last_report().failures[0].message == cooked.get_error().to_string());
        CHECK(fixture.cooker.last_report().failures[0].message.ends_with(": the content names no font"));
        CHECK_FALSE(fixture.pipeline.fileSystem->exists("export"));
    }

    TEST_CASE("asset_cooker - export inspectors' notices are sorted and unique, components name their first member") {
        referenced_fixture fixture(cooker_inspect, cooker_inspect);
        const std::string first = fixture.write_engine("fonts/a.cwr", "font a needs freetype");
        const std::string second = fixture.write_engine("fonts/b.cwr", "font b needs freetype harfbuzz");
        fixture.pipeline.write_source("hud.ta", "dep-path engine://fonts/a.cwr\ndep-path engine://fonts/b.cwr\nhud");
        fixture.scan();
        const asset_id hud = fixture.pipeline.id_of("hud.ta");

        core::result<cook_report> report = fixture.cooker.cook(fixture.settings_for({hud}));
        CONJURE_REQUIRE_OK(report);
        const std::vector<std::string> notices = {
          "a notice every member gives",
          "ships assets://hud.ta",
          "ships " + first,
          "ships " + second
        };
        CHECK(report.value().notices == notices);
        REQUIRE(report.value().runtimeComponents.size() == 2);
        const cook_runtime_component &freetype = report.value().runtimeComponents[0];
        const cook_runtime_component &harfbuzz = report.value().runtimeComponents[1];
        CHECK(freetype.component == "freetype");
        CHECK(harfbuzz.component == "harfbuzz");
        CHECK(harfbuzz.firstMember == fixture.id_at(second));
        CHECK(harfbuzz.assetPath == second);
        // Two members need freetype: the first in uuid order is named.
        const asset_id firstNeeding = std::min(fixture.id_at(first), fixture.id_at(second));
        CHECK(freetype.firstMember == firstNeeding);
        CHECK(freetype.assetPath == (firstNeeding == fixture.id_at(first) ? first : second));
        CHECK(report.value().failures.empty());
        CHECK(fixture.open_pack().find(fixture.id_at(first)) != nullptr);
    }

    TEST_CASE("asset_cooker - an export inspector's refusal fails the cook, names the member and writes nothing") {
        referenced_fixture fixture(cooker_inspect);
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        const std::string refused = fixture.write_engine("fonts/refused.cwr", "refuse to ship needs freetype");
        fixture.pipeline.write_source("hud.ta", "dep-path engine://fonts/refused.cwr\nhud");
        fixture.scan();

        const asset_id hud = fixture.pipeline.id_of("hud.ta");
        core::result<cook_report> report = fixture.cooker.cook(fixture.settings_for({hud}));
        CONJURE_CHECK_ERROR(report, assets_error::IMPORT_FAILED);
        CHECK_FALSE(fixture.pipeline.fileSystem->exists("export"));
        const cook_report &last = fixture.cooker.last_report();
        REQUIRE(last.failures.size() == 1);
        CHECK(last.failures[0].id == fixture.id_at(refused));
        CHECK(last.failures[0].assetPath == refused);
        CHECK(last.failures[0].message == "refused " + refused);
        CHECK(last.assetCount == 0);
        CHECK(logs.contains(core::log_level::ERR, "refused " + refused));
    }

    TEST_CASE("asset_cooker - a type without an export inspector cooks as before") {
        referenced_fixture fixture(cooker_inspect);
        fixture.scan();
        core::result<cook_report> report = fixture.cooker.cook(fixture.settings_for({fixture.top}));
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().notices.empty());
        CHECK(report.value().runtimeComponents.empty());
        CHECK(report.value().assetCount == 3);
    }

    TEST_CASE("asset_cooker - records under a root prefix are cooked without a root naming them") {
        // One case for each kind of cook: from named roots and of everything.
        conjure::testing::log_capture logs = {};
        constexpr std::array<std::pair<std::string_view, std::string_view>, 4> FILES = {{
          {"alpha/level.ta", "level"},
          {"alpha/deep/part.ta", "part"},
          {"alphabet/other.ta", "other"},
          {"beta/tool.ta", "tool"},
        }};
        modules_fixture fixture(FILES);
        cook_settings settings = fixture.settings_for({fixture.leaf});
        usize projectAssets = 1;
        SUBCASE("from roots") {}
        SUBCASE("everything") {
            settings.includeAll = true;
            projectAssets = 4;
        }
        settings.skipPrefixes = {"modules://"};
        settings.rootPrefixes = {"modules://alpha/"};
        const core::result<cook_report> report = fixture.cooker.cook(settings);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().assetCount == projectAssets + 2);
        CHECK(report.value().warnings.empty());
        CHECK(fixture.packed("modules://alpha/level.ta"));
        CHECK(fixture.packed("modules://alpha/deep/part.ta"));
        // The prefix ends at the folder's name.
        CHECK_FALSE(fixture.packed("modules://alphabet/other.ta"));
        CHECK_FALSE(fixture.packed("modules://beta/tool.ta"));
        pack_reader reader = fixture.open_pack();
        const pack_toc_entry *level = reader.find(fixture.id_at("modules://alpha/level.ta"));
        REQUIRE(level != nullptr);
        CHECK(reader.name_of(*level) == "modules://alpha/level.ta");
    }

    TEST_CASE("asset_cooker - a record under a skip prefix is cooked only when it is named or depended on") {
        conjure::testing::log_capture logs = {};
        constexpr std::array<std::pair<std::string_view, std::string_view>, 5> FILES = {{
          {"tools/skipped.ta", "skipped"},
          {"tools/named.ta", "named"},
          {"tools/needed.ta", "needed"},
          {"tools/user.ta", "dep-path needed.ta\nuser"},
          {"tools/deleted.ta", "deleted"},
        }};
        modules_fixture fixture(FILES);
        // A deleted file of a module that does not ship is nobody's concern: no warning names it.
        CONJURE_REQUIRE_OK(fixture.modules.remove("tools/deleted.ta"));
        CONJURE_REQUIRE_OK(fixture.modules.remove("tools/deleted.ta.meta"));
        cook_settings settings = fixture.settings_for({});
        settings.includeAll = true;
        settings.skipPrefixes = {"modules://"};
        settings.alwaysInclude = {fixture.id_at("modules://tools/named.ta")};
        settings.roots = {fixture.id_at("modules://tools/user.ta")};
        const core::result<cook_report> report = fixture.cooker.cook(settings);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().warnings.empty());
        CHECK(report.value().assetCount == 7);   // the fixture's four, and named, user and needed
        CHECK(fixture.packed("modules://tools/named.ta"));
        CHECK(fixture.packed("modules://tools/needed.ta"));
        CHECK_FALSE(fixture.packed("modules://tools/skipped.ta"));
    }

    TEST_CASE("asset_cooker - a stray under a root prefix is a warning, and a broken meta there fails the cook") {
        conjure::testing::log_capture logs = {};
        constexpr std::array<std::pair<std::string_view, std::string_view>, 3> FILES = {{
          {"alpha/level.ta", "level"},
          {"alpha/readme.xyz", "no importer"},
          {"alpha/gone.ta", "gone"},
        }};
        modules_fixture fixture(FILES);
        cook_settings settings = fixture.settings_for({fixture.leaf});
        settings.rootPrefixes = {"modules://alpha/"};
        SUBCASE("strays") {
            CONJURE_REQUIRE_OK(fixture.modules.remove("alpha/gone.ta"));
            CONJURE_REQUIRE_OK(fixture.modules.remove("alpha/gone.ta.meta"));
            const core::result<cook_report> report = fixture.cooker.cook(settings);
            CONJURE_REQUIRE_OK(report);
            CHECK(report.value().assetCount == 2);
            CHECK(report.value().warnings.size() == 2);
            CHECK(has_warning(report.value(), "'modules://alpha/readme.xyz' skipped: record is NO_IMPORTER"));
            CHECK(has_warning(report.value(), "'modules://alpha/gone.ta' skipped: record is MISSING_SOURCE"));
        }
        SUBCASE("a broken meta") {
            logs.allow_errors();
            CONJURE_REQUIRE_OK(fixture.modules.write_file("alpha/gone.ta.meta", bytes_of("not a meta")));
            CONJURE_CHECK_ERROR(fixture.cooker.cook(settings), assets_error::IMPORT_FAILED);
            const cook_report &report = fixture.cooker.last_report();
            REQUIRE(report.failures.size() == 1);
            CHECK(report.failures[0].assetPath == "modules://alpha/gone.ta");
            CHECK(report.failures[0].message == DAMAGED_META);
            CHECK_FALSE(fixture.pipeline.fileSystem->exists("export/content.cpak"));
        }
    }

    TEST_CASE("regression - #424 a broken record of a file that is never packed does not fail a cook of everything") {
        // A script copied outside the editor together with its .meta: two files with one uuid. The game holds neither
        // file, so nothing about their records may stop its export, nor be a warning in it.
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        cook_fixture fixture(0, false);
        CONJURE_REQUIRE_OK(fixture.pipeline.importers.register_importer(std::make_unique<cooker_source_importer>()));
        asset_type_desc source = {};
        source.id = make_asset_type_id(COOKER_SOURCE_NAME);
        source.name = std::string(COOKER_SOURCE_NAME);
        source.flags = asset_type_flags::EXCLUDE_FROM_PACK;
        CONJURE_REQUIRE_OK(fixture.pipeline.manager->types().register_type(std::move(source)));
        fixture.pipeline.write_source("door.src", "door");
        fixture.pipeline.write_source("swing.src", "swing");
        fixture.scan();
        core::vfs::file_system &files = *fixture.pipeline.fileSystem;
        asset_record_status expected = asset_record_status::OK;
        std::string_view broken = "door.src";
        SUBCASE("copied with its .meta") {
            const core::result<std::vector<std::byte>> meta = files.read_file("assets/door.src.meta");
            CONJURE_REQUIRE_OK(meta);
            CONJURE_REQUIRE_OK(files.write_file("assets/door copy.src", bytes_of("door")));
            CONJURE_REQUIRE_OK(files.write_file("assets/door copy.src.meta", meta.value()));
            expected = asset_record_status::DUPLICATE_UUID;
            broken = "door copy.src";
        }
        SUBCASE("a .meta that cannot be read") {
            CONJURE_REQUIRE_OK(files.write_file("assets/door.src.meta", bytes_of("<<<<<<< ours")));
            expected = asset_record_status::META_INVALID;
        }
        SUBCASE("renamed, its .meta left behind") {
            CONJURE_REQUIRE_OK(files.remove("assets/door.src"));
            CONJURE_REQUIRE_OK(files.write_file("assets/gate.src", bytes_of("door")));
            expected = asset_record_status::MISSING_SOURCE;
        }
        cook_settings everything = fixture.settings_for({});
        everything.includeAll = true;
        cook_settings folder = fixture.settings_for({fixture.top});
        folder.rootPrefixes = {"assets://"};
        for (const cook_settings &settings : {everything, folder}) {
            CAPTURE(settings.includeAll);
            const core::result<cook_report> report = fixture.cooker.cook(settings);
            CONJURE_REQUIRE_OK(report);
            const std::vector<asset_record> records = fixture.pipeline.database->records();
            CHECK(std::any_of(records.begin(), records.end(), [&](const asset_record &record) {
                return record.relativePath == broken && record.status == expected;
            }));
            CHECK(report.value().failures.empty());
            CHECK(report.value().warnings.empty());
            CHECK(report.value().assetCount == 4);
        }
    }

    TEST_CASE("asset_cooker - a file no importer reads needs no .meta in a folder that takes none") {
        // A plugin outside the project: the scan writes no .meta there, and one .DS_Store stopped every export.
        conjure::testing::log_capture logs = {};
        constexpr std::array<std::pair<std::string_view, std::string_view>, 1> FILES = {{{"alpha/level.ta", "level"}}};
        modules_fixture fixture(FILES);
        cook_settings settings = fixture.settings_for({fixture.leaf});
        settings.rootPrefixes = {"modules://alpha/"};
        std::string_view failing = {};
        SUBCASE("from roots") {}
        SUBCASE("everything") {
            settings.includeAll = true;
        }
        SUBCASE("a file an importer reads") {
            failing = "modules://alpha/new.ta";
            CONJURE_REQUIRE_OK(fixture.modules.write_file("alpha/new.ta", bytes_of("new")));
        }
        SUBCASE("a broken .meta of a file no importer reads") {
            failing = "modules://alpha/notes.xyz";
            CONJURE_REQUIRE_OK(fixture.modules.write_file("alpha/notes.xyz", bytes_of("notes")));
            CONJURE_REQUIRE_OK(fixture.modules.write_file("alpha/notes.xyz.meta", bytes_of("not a meta")));
        }
        CONJURE_REQUIRE_OK(fixture.modules.write_file("alpha/.DS_Store", bytes_of("finder")));
        CONJURE_REQUIRE_OK(fixture.modules.write_file("alpha/README", bytes_of("read me")));
        fixture.modules.set_read_only(true);
        if (!failing.empty()) {
            logs.allow_errors();
        }

        const core::result<cook_report> ran = fixture.cooker.cook(settings);
        const cook_report &report = fixture.cooker.last_report();
        CHECK(has_warning(report, "'modules://alpha/.DS_Store' skipped: it has no .meta, and no importer reads it"));
        CHECK(has_warning(report, "'modules://alpha/README' skipped: it has no .meta, and no importer reads it"));
        CHECK(report.warnings.size() == 2);
        CHECK_FALSE(fixture.modules.exists("alpha/README.meta"));
        if (failing.empty()) {
            CONJURE_REQUIRE_OK(ran);
            CHECK(fixture.packed("modules://alpha/level.ta"));
            return;
        }
        CONJURE_CHECK_ERROR(ran, assets_error::IMPORT_FAILED);
        REQUIRE(report.failures.size() == 1);
        CHECK(report.failures[0].assetPath == failing);
        CHECK(report.failures[0].message == DAMAGED_META);
    }

    TEST_CASE("asset_cooker - a .meta that lacks a new sub-asset and cannot be written is named as out of date") {
        // It read "record is MISSING_SOURCE" for a file that is there.
        conjure::testing::log_capture logs = {};
        constexpr std::array<std::pair<std::string_view, std::string_view>, 1> FILES = {{
          {"alpha/robot.ta", "sub arm\nrobot"},
        }};
        modules_fixture fixture(FILES);
        fixture.modules.set_read_only(true);
        cook_settings settings = fixture.settings_for({fixture.leaf});
        settings.rootPrefixes = {"modules://alpha/"};
        CONJURE_REQUIRE_OK(fixture.cooker.cook(settings));
        CHECK(logs.contains(core::log_level::WARN, "modules://alpha/robot.ta: its .meta is out of date"));
        const asset_id arm = fixture.id_at("modules://alpha/robot.ta#arm");

        constexpr std::string_view REASON =
          "the .meta of 'alpha/robot.ta' is out of date: it does not list 'arm'. Import the file again where its .meta "
          "can be written, and keep the new .meta with it";
        settings.outputDirectory = "export_again";
        SUBCASE("nothing needs the sub-asset") {
            const core::result<cook_report> report = fixture.cooker.cook(settings);
            CONJURE_REQUIRE_OK(report);
            CHECK(report.value().warnings.size() == 1);
            CHECK(has_warning(report.value(), std::format("'modules://alpha/robot.ta#arm' skipped: {}", REASON)));
        }
        SUBCASE("an asset needs it") {
            logs.allow_errors();
            fixture.pipeline.write_source("user.ta", std::format("dep {}\nuser", arm));
            settings.includeAll = true;
            CONJURE_CHECK_ERROR(fixture.cooker.cook(settings), assets_error::IMPORT_FAILED);
            const cook_report &report = fixture.cooker.last_report();
            REQUIRE(report.failures.size() == 1);
            CHECK(report.failures[0].assetPath == "modules://alpha/robot.ta#arm");
            CHECK(report.failures[0].message == REASON);
            CHECK(report.warnings.empty());
        }
    }

    TEST_CASE("asset_cooker - a COOK_WHEN_REFERENCED record under a root prefix that nothing reaches is a warning") {
        conjure::testing::log_capture logs = {};
        constexpr std::array<std::pair<std::string_view, std::string_view>, 4> FILES = {{
          {"alpha/used.cwr", "used font"},
          {"alpha/unused.cwr", "unused font"},
          {"alpha/broken.cwr", "broken"},
          {"alpha/hud.ta", "dep-path used.cwr\nhud"},
        }};
        modules_fixture fixture(FILES);
        cook_settings settings = fixture.settings_for({fixture.leaf});
        settings.includeAll = false;
        SUBCASE("from roots") {}
        SUBCASE("everything") {
            settings.includeAll = true;
        }
        settings.rootPrefixes = {"modules://alpha/"};
        // Known from an earlier import, so the broken one is left out by its type and is one warning, not two.
        CONJURE_REQUIRE_OK(fixture.modules.write_file("alpha/broken.cwr", bytes_of("whole")));
        fixture.pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.modules.write_file("alpha/broken.cwr", bytes_of("broken again")));
        logs.allow_errors();   // the import that fails says so

        const core::result<cook_report> report = fixture.cooker.cook(settings);
        CONJURE_REQUIRE_OK(report);
        CHECK(fixture.packed("modules://alpha/used.cwr"));
        CHECK_FALSE(fixture.packed("modules://alpha/unused.cwr"));
        CHECK(report.value().warnings.size() == 2);
        CHECK(has_warning(
          report.value(),
          "'modules://alpha/unused.cwr' not cooked: its type ships only when something references it"
        ));
        const std::vector<std::string> &warnings = report.value().warnings;
        CHECK(std::count_if(warnings.begin(), warnings.end(), [](const std::string &text) {
            return text.starts_with("'modules://alpha/broken.cwr' not cooked: nothing reaches it and its import");
        }) == 1);
    }
}
