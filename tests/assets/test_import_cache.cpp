#include "conjure/testing/doctest.h"
#include "conjure/testing/log_capture.h"
#include "assets_test_support.h"

#include "conjure/assets/asset_cache.h"
#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_meta.h"

#include <algorithm>
#include <array>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::assets;
using namespace conjure::assets::testing;

namespace {
    std::vector<std::byte> blob_bytes(const pipeline_fixture &fixture, const asset_id &id) {
        core::result<std::vector<std::byte>> bytes = fixture.fileSystem->read_file(fixture.cache().blob_path(id));
        CONJURE_REQUIRE_OK(bytes);
        return bytes.value();
    }

    /// <summary>
    /// How many files under the cache root still carry a temporary's name.
    /// </summary>
    usize temporaries_in_cache(const pipeline_fixture &fixture) {
        usize count = 0;
        CONJURE_REQUIRE_OK(fixture.fileSystem->enumerate(
          fixture.cache().root(),
          core::vfs::enumerate_flags::RECURSIVE | core::vfs::enumerate_flags::FILES,
          [&count](std::string_view path, const core::vfs::file_stat &) {
              count += path.find(".tmp") != std::string_view::npos ? 1u : 0u;
          }
        ));
        return count;
    }

    /// <summary>
    /// Where the A9-5 cases start: robot.ta with two sub-assets, imported as "v1", then rewritten on disk as "v2".
    /// The blobs are the cached files of "v1".
    /// </summary>
    struct rewritten_robot {
        asset_id robot = {};
        asset_id body = {};
        asset_id head = {};
        std::vector<std::byte> robotBlob = {};
        std::vector<std::byte> bodyBlob = {};
        std::vector<std::byte> headBlob = {};
    };

    rewritten_robot import_then_rewrite_robot(pipeline_fixture &fixture) {
        fixture.write_source("robot.ta", "sub Body\nsub Head\nv1");
        fixture.scan_and_import();
        rewritten_robot result = {};
        result.robot = fixture.id_of("robot.ta");
        result.body = fixture.database->find_by_path("assets://robot.ta#Body").value();
        result.head = fixture.database->find_by_path("assets://robot.ta#Head").value();
        result.robotBlob = blob_bytes(fixture, result.robot);
        result.bodyBlob = blob_bytes(fixture, result.body);
        result.headBlob = blob_bytes(fixture, result.head);
        fixture.write_source("robot.ta", "sub Body\nsub Head\nv2");
        return result;
    }

    void check_robot_is_whole_at(const pipeline_fixture &fixture, const rewritten_robot &robot, std::string_view text) {
        CHECK(text_of(fixture.cache().read(robot.robot).value().payload) == text);
        CHECK(text_of(fixture.cache().read(robot.body).value().payload) == "Body:" + std::string(text));
        CHECK(text_of(fixture.cache().read(robot.head).value().payload) == "Head:" + std::string(text));
    }

    constexpr std::array<std::string_view, 1> RACE_EXTENSIONS = {".race"};

    /// <summary>
    /// Rewrites assets/x.race while importing it, as an editor saving the file mid-import would,
    /// and imports the bytes it was handed.
    /// </summary>
    class rewriting_importer final : public asset_importer {
        private:
            core::vfs::memory_file_system *mFileSystem = nullptr;

        public:
            explicit rewriting_importer(core::vfs::memory_file_system &fileSystem);
            ~rewriting_importer() override;

        public:
            [[nodiscard]] std::string_view id() const noexcept override;
            [[nodiscard]] u32 version() const noexcept override;
            [[nodiscard]] std::span<const std::string_view> extensions() const noexcept override;
            [[nodiscard]] core::result<import_output> import(import_context &context) const override;
    };

    rewriting_importer::rewriting_importer(core::vfs::memory_file_system &fileSystem) :
        mFileSystem(&fileSystem) {}

    rewriting_importer::~rewriting_importer() {}

    std::string_view rewriting_importer::id() const noexcept {
        return "conjure.test.rewriting";
    }

    u32 rewriting_importer::version() const noexcept {
        return 1;
    }

    std::span<const std::string_view> rewriting_importer::extensions() const noexcept {
        return RACE_EXTENSIONS;
    }

    core::result<import_output> rewriting_importer::import(import_context &context) const {
        CONJURE_TRY(mFileSystem->write_file("assets/x.race", bytes_of("after, longer")));
        import_output output = {};
        imported_asset primary = {};
        primary.type = asset_type_traits<test_asset>::id();
        primary.payload.assign(context.source_bytes().begin(), context.source_bytes().end());
        output.assets.push_back(std::move(primary));
        return output;
    }
}

TEST_SUITE("assets/import_cache") {

    TEST_CASE("import - unchanged input imports nothing") {
        pipeline_fixture fixture = {};
        fixture.write_source("a.ta", "A");
        fixture.write_source("b.ta", "B");
        CONJURE_REQUIRE_OK(fixture.database->scan());
        core::result<import_report> first = fixture.database->import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(first);
        CHECK(first.value().sourcesImported == 2);
        CHECK(first.value().assetsProduced == 2);
        CHECK(first.value().changed.size() == 2);
        CHECK(fixture.fileSystem->exists(".conjure/cache/import_log.txt"));

        CONJURE_REQUIRE_OK(fixture.database->scan());
        CHECK(fixture.database->stale_ids().empty());
        core::result<import_report> second = fixture.database->import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(second);
        CHECK(second.value().sourcesImported == 0);
        CHECK(second.value().changed.empty());
    }

    TEST_CASE("import - stale on source, settings, importer version, type version and platform change") {
        pipeline_fixture fixture = {};
        fixture.write_source("a.ta", "A");
        fixture.scan_and_import();
        const asset_id id = fixture.id_of("a.ta");

        SUBCASE("source change") {
            fixture.write_source("a.ta", "A changed");
            CONJURE_REQUIRE_OK(fixture.database->scan());
            CHECK(fixture.database->stale_ids() == std::vector<asset_id>{id});
        }
        SUBCASE("settings change") {
            asset_meta meta = fixture.database->read_meta(id).value();
            meta.settings = core::json::object({{"upper", true}});
            CONJURE_REQUIRE_OK(write_asset_meta(*fixture.fileSystem, "assets/a.ta.meta", meta));
            CONJURE_REQUIRE_OK(fixture.database->scan());
            CHECK(fixture.database->stale_ids() == std::vector<asset_id>{id});
        }
        SUBCASE("importer version change") {
            CONJURE_REQUIRE_OK(fixture.importers.unregister_importer(std::string(test_importer::ID)));
            CONJURE_REQUIRE_OK(fixture.importers.register_importer(std::make_unique<test_importer>(2)));
            CONJURE_REQUIRE_OK(fixture.database->scan());
            CHECK(fixture.database->stale_ids() == std::vector<asset_id>{id});
            CONJURE_REQUIRE_OK(fixture.database->import_stale(fixture.jobs));
            CHECK(fixture.cache().read_header(id).value().importerVersion == 2);
            CHECK(fixture.database->find(id)->importerVersion == 2);
        }
        SUBCASE("type version change") {
            asset_type_registry types = {};
            CONJURE_REQUIRE_OK(
              types.register_type(make_asset_type_desc<test_asset>(std::make_unique<test_loader>(), 2))
            );
            asset_database bumped(*fixture.fileSystem, fixture.importers, types);
            CONJURE_REQUIRE_OK(bumped.add_mount("assets", "assets"));
            CONJURE_REQUIRE_OK(bumped.add_mount("engine", "engine"));
            CONJURE_REQUIRE_OK(bumped.open(".conjure/cache", "test"));
            CONJURE_REQUIRE_OK(bumped.scan());
            CHECK(bumped.stale_ids() == std::vector<asset_id>{id});
        }
        SUBCASE("platform change") {
            asset_database other(*fixture.fileSystem, fixture.importers, fixture.manager->types());
            CONJURE_REQUIRE_OK(other.add_mount("assets", "assets"));
            CONJURE_REQUIRE_OK(other.add_mount("engine", "engine"));
            CONJURE_REQUIRE_OK(other.open(".conjure/cache", "otherplatform"));
            CONJURE_REQUIRE_OK(other.scan());
            CHECK(other.stale_ids() == std::vector<asset_id>{id});
            CHECK(fixture.database->stale_ids().empty());
        }
        SUBCASE("unchanged") {
            CONJURE_REQUIRE_OK(fixture.database->scan());
            CHECK(fixture.database->stale_ids().empty());
        }
    }

    TEST_CASE("import - a failed import keeps the previous blob and flags the record") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        fixture.write_source("a.ta", "good");
        fixture.scan_and_import();
        const asset_id id = fixture.id_of("a.ta");
        const std::vector<std::byte> before = blob_bytes(fixture, id);

        fixture.write_source("a.ta", "fail\nbroken");
        CONJURE_REQUIRE_OK(fixture.database->scan());
        core::result<import_report> report = fixture.database->import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().sourcesFailed == 1);
        REQUIRE(report.value().failures.size() == 1);
        CHECK(report.value().failures[0].id == id);
        CHECK(report.value().failures[0].assetPath == "assets://a.ta");
        CHECK(fixture.database->find(id)->status == asset_record_status::IMPORT_FAILED);
        CHECK(blob_bytes(fixture, id) == before);
        CHECK(logs.contains(core::log_level::ERR, "assets://a.ta"));

        core::result<std::string> log = fixture.fileSystem->read_text_file(".conjure/cache/import_log.txt");
        CONJURE_REQUIRE_OK(log);
        CHECK(log.value().find("FAILED") != std::string::npos);

        // The failed source stays stale and recovers once fixed.
        CONJURE_REQUIRE_OK(fixture.database->scan());
        CHECK(fixture.database->stale_ids() == std::vector<asset_id>{id});
        fixture.write_source("a.ta", "fixed");
        fixture.scan_and_import();
        CHECK(fixture.database->find(id)->status == asset_record_status::OK);
        CHECK(text_of(fixture.cache().read(id).value().payload) == "fixed");
    }

    TEST_CASE("import - warnings, unknown types and bad dependency paths are reported") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        fixture.write_source("warn.ta", "warn careful\nfine");
        fixture.write_source("badref.ta", "dep-path missing.ta\nx");
        fixture.write_source("boom.bad", "x");
        CONJURE_REQUIRE_OK(fixture.database->scan());
        core::result<import_report> report = fixture.database->import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().sourcesImported == 1);
        CHECK(report.value().sourcesFailed == 2);
        REQUIRE(report.value().warnings.size() == 1);
        CHECK(report.value().warnings[0] == "assets://warn.ta: careful");
        CHECK(fixture.database->find(fixture.id_of("boom.bad"))->status == asset_record_status::IMPORT_FAILED);
        CHECK(fixture.database->find(fixture.id_of("badref.ta"))->status == asset_record_status::IMPORT_FAILED);
    }

    TEST_CASE("import - sub-asset ids are stable across two imports and dropped sub-assets leave") {
        pipeline_fixture fixture = {};
        fixture.write_source("robot.ta", "sub Body\nsub Head\nrobot");
        fixture.scan_and_import();
        const asset_id body = fixture.database->find_by_path("assets://robot.ta#Body").value();
        const asset_id head = fixture.database->find_by_path("assets://robot.ta#Head").value();
        CHECK(fixture.cache().contains(body));
        CHECK(fixture.cache().contains(head));

        fixture.write_source("robot.ta", "sub Body\nrobot v2");
        fixture.scan_and_import();
        CHECK(fixture.database->find_by_path("assets://robot.ta#Body") == body);
        CHECK_FALSE(fixture.database->find_by_path("assets://robot.ta#Head").has_value());
        CHECK(text_of(fixture.cache().read(body).value().payload) == "Body:robot v2");

        // The meta is append-only: Head keeps its uuid for when it comes back.
        const asset_meta meta = fixture.database->read_meta(fixture.id_of("robot.ta")).value();
        REQUIRE(meta.find_sub_asset("Head") != nullptr);
        CHECK(meta.find_sub_asset("Head")->id == head);
        fixture.write_source("robot.ta", "sub Body\nsub Head\nrobot v3");
        fixture.scan_and_import();
        CHECK(fixture.database->find_by_path("assets://robot.ta#Head") == head);
    }

    TEST_CASE("regression - a dropped sub-asset does not make its source stale after a rescan or a meta write") {
        pipeline_fixture fixture = {};
        fixture.write_source("robot.ta", "sub Body\nsub Head\nrobot");
        fixture.scan_and_import();
        const asset_id robot = fixture.id_of("robot.ta");
        const asset_id head = fixture.database->find_by_path("assets://robot.ta#Head").value();
        fixture.write_source("robot.ta", "sub Body\nrobot v2");
        fixture.scan_and_import();

        // The importer dropped Head: its blob is gone and a rescan does not bring its record back.
        CHECK_FALSE(fixture.cache().contains(head));
        CONJURE_REQUIRE_OK(fixture.database->scan());
        CHECK(fixture.database->stale_ids().empty());
        CHECK_FALSE(fixture.database->find_by_path("assets://robot.ta#Head").has_value());
        CHECK_FALSE(fixture.database->find(head).has_value());

        // Neither does an inspector write of the unchanged meta, which still lists Head.
        const asset_meta meta = fixture.database->read_meta(robot).value();
        REQUIRE(meta.find_sub_asset("Head") != nullptr);
        CONJURE_REQUIRE_OK(fixture.database->write_meta(robot, meta));
        CHECK(fixture.database->stale_ids().empty());
        CHECK_FALSE(fixture.database->find_by_path("assets://robot.ta#Head").has_value());
        CONJURE_REQUIRE_OK(fixture.database->scan());
        CHECK(fixture.database->stale_ids().empty());
    }

    TEST_CASE("regression - a source rewritten while it is imported stays stale") {
        pipeline_fixture fixture = {};
        std::unique_ptr<rewriting_importer> rewriting = std::make_unique<rewriting_importer>(*fixture.fileSystem);
        CONJURE_REQUIRE_OK(fixture.importers.register_importer(std::move(rewriting)));
        fixture.write_source("x.race", "before");
        fixture.scan_and_import();
        const asset_id id = fixture.id_of("x.race");
        CHECK(text_of(fixture.cache().read(id).value().payload) == "before");

        // The blob was built from "before"; the file now holds "after, longer", so it is stale.
        CONJURE_REQUIRE_OK(fixture.database->scan());
        CHECK(fixture.database->stale_ids() == std::vector<asset_id>{id});
    }

    TEST_CASE("import - the blob header records the hashes the stale check compares") {
        pipeline_fixture fixture = {};
        fixture.write_source("a.ta", "A");
        fixture.scan_and_import();
        const asset_id id = fixture.id_of("a.ta");
        const asset_record record = fixture.database->find(id).value();
        const cooked_blob_header header = fixture.cache().read_header(id).value();
        CHECK(header.sourceHash == record.sourceHash);
        CHECK(header.settingsHash == record.settingsHash);
        CHECK(header.importerVersion == 1);
        CHECK(header.typeVersion == 1);
        CHECK(header.type == asset_type_traits<test_asset>::id());
        CHECK(header.payloadHash == record.payloadHash);
        CHECK(record.type == asset_type_traits<test_asset>::id());
    }

    TEST_CASE("import - a corrupt cached blob is stale and re-imported") {
        pipeline_fixture fixture = {};
        fixture.write_source("a.ta", "A");
        fixture.scan_and_import();
        const asset_id id = fixture.id_of("a.ta");
        CONJURE_REQUIRE_OK(fixture.fileSystem->write_file(fixture.cache().blob_path(id), bytes_of("junk")));
        CONJURE_REQUIRE_OK(fixture.database->scan());
        CHECK(fixture.database->stale_ids() == std::vector<asset_id>{id});
        CONJURE_REQUIRE_OK(fixture.database->import_stale(fixture.jobs));
        CHECK(text_of(fixture.cache().read(id).value().payload) == "A");
    }

    TEST_CASE("import - parallel import of 1000 sources equals the serial result byte for byte [parallel]") {
        constexpr u32 COUNT = 1000;
        pipeline_fixture serial(0);
        pipeline_fixture parallel(4);
        for (u32 index = 0; index < COUNT; ++index) {
            const std::string name = "many/" + std::to_string(index) + ".ta";
            const std::string text = "sub Part\ncontent " + std::to_string(index * 7919);
            serial.write_source(name, text);
            parallel.write_source(name, text);
        }
        serial.scan_and_import();
        // Share the metas so both fixtures use the same uuids.
        CONJURE_REQUIRE_OK(serial.fileSystem->enumerate(
          "assets",
          core::vfs::enumerate_flags::RECURSIVE | core::vfs::enumerate_flags::FILES,
          [&](std::string_view path, const core::vfs::file_stat &) {
              if (is_meta_path(path)) {
                  CONJURE_REQUIRE_OK(parallel.fileSystem->write_file(path, serial.fileSystem->read_file(path).value()));
              }
          }
        ));
        CONJURE_REQUIRE_OK(parallel.database->scan());
        core::result<import_report> report = parallel.database->import_stale(parallel.jobs);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().sourcesImported == COUNT);
        CHECK(report.value().sourcesFailed == 0);
        CHECK(parallel.database->record_count() == COUNT * 2);

        u32 compared = 0;
        for (const asset_record &record : serial.database->records()) {
            CAPTURE(record.relativePath);
            REQUIRE(parallel.database->find(record.id).has_value());
            CHECK(blob_bytes(serial, record.id) == blob_bytes(parallel, record.id));
            ++compared;
        }
        CHECK(compared == COUNT * 2);
    }

    TEST_CASE("regression - code sweep F301 importing one source re-checks only that source") {
        using operation = probe_file_system::operation;
        constexpr u32 SOURCE_COUNT = 100;
        pipeline_fixture fixture(PROBED_DATABASE);
        for (u32 index = 0; index < SOURCE_COUNT; ++index) {
            fixture.write_source("many/" + std::to_string(index) + ".ta", "content " + std::to_string(index));
        }
        fixture.scan_and_import();
        const asset_id changed = fixture.id_of("many/42.ta");

        // One file saved in an art tool, imported the way hot reload does it, without a scan.
        fixture.write_source("many/42.ta", "content changed");
        fixture.probe.reset_counts();
        core::result<import_report> report = fixture.database->import(std::vector<asset_id>{changed}, fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().sourcesImported == 1);
        CHECK(fixture.probe.count(operation::OPEN_READ, ".cab") <= 2);
        CHECK(fixture.database->stale_ids().empty());
        CHECK(text_of(fixture.cache().read(changed).value().payload) == "content changed");
    }

    TEST_CASE("regression - code sweep F301 an import with nothing to do writes no log and no snapshot") {
        using operation = probe_file_system::operation;
        pipeline_fixture fixture(PROBED_DATABASE);
        fixture.write_source("a.ta", "A");
        fixture.scan_and_import();
        const auto index_writes = [&fixture]() {
            usize writes = 0;
            for (const std::string_view file : {"db.bin", "import_log"}) {
                writes += fixture.probe.count(operation::WRITE_FILE, file);
                writes += fixture.probe.count(operation::WRITE_FILE_ATOMIC, file);
            }
            return writes;
        };

        SUBCASE("nothing is stale") {
            fixture.probe.reset_counts();
            core::result<import_report> report = fixture.database->import_stale(fixture.jobs);
            CONJURE_REQUIRE_OK(report);
            CHECK(report.value().sourcesImported == 0);
            CHECK(index_writes() == 0);
        }
        SUBCASE("only ids that cannot import") {
            CONJURE_REQUIRE_OK(fixture.database->mark_source_missing(fixture.id_of("a.ta")));
            fixture.probe.reset_counts();
            const std::vector<asset_id> ids = {fixture.id_of("a.ta"), test_id(999)};
            core::result<import_report> report = fixture.database->import(ids, fixture.jobs);
            CONJURE_REQUIRE_OK(report);
            CHECK(report.value().sourcesSkipped == 2);
            CHECK(index_writes() == 0);
        }
    }

    TEST_CASE(
      "regression - A9-4 importing a source whose meta repeats another source's sub-asset uuid leaves the other "
      "source's blob and record alone"
    ) {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        fixture.write_source("robot.ta", "sub Body\nrobot");
        fixture.scan_and_import();
        const asset_id robot = fixture.id_of("robot.ta");
        const asset_id body = fixture.database->find_by_path("assets://robot.ta#Body").value();
        const asset_record bodyBefore = fixture.database->find(body).value();
        const std::vector<std::byte> blobBefore = blob_bytes(fixture, body);

        // The model and its meta copied in a file manager, and only the top uuid changed by hand.
        asset_meta copied = fixture.database->read_meta(robot).value();
        copied.id = test_id(77);
        fixture.write_source("robot2.ta", "sub Body\nsecond robot");
        CONJURE_REQUIRE_OK(write_asset_meta(*fixture.fileSystem, "assets/robot2.ta.meta", copied));
        const std::string metaText = fixture.fileSystem->read_text_file("assets/robot2.ta.meta").value();
        CONJURE_REQUIRE_OK(fixture.database->scan());
        const asset_id copy = fixture.id_of("robot2.ta");
        REQUIRE(copy == test_id(77));
        core::result<import_report> report = fixture.database->import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(report);

        // The original keeps its record and its cached file, byte for byte.
        const asset_record bodyAfter = fixture.database->find(body).value();
        CHECK(bodyAfter.parentId == robot);
        CHECK(bodyAfter.relativePath == "robot.ta");
        CHECK(bodyAfter.payloadHash == bodyBefore.payloadHash);
        CHECK(bodyAfter.sourceHash == bodyBefore.sourceHash);
        CHECK(blob_bytes(fixture, body) == blobBefore);
        CHECK(fixture.database->find_by_path("assets://robot.ta#Body") == body);
        CHECK_FALSE(fixture.database->find_by_path("assets://robot2.ta#Body").has_value());

        // The copy is refused before its importer runs, and the error names the asset the uuid belongs to.
        CHECK(report.value().sourcesImported == 0);
        CHECK(fixture.database->find(copy)->status == asset_record_status::IMPORT_FAILED);
        CHECK_FALSE(fixture.cache().contains(copy));
        REQUIRE(report.value().failures.size() == 1);
        CHECK(report.value().failures[0].id == copy);
        CHECK(report.value().failures[0].message.find("assets://robot.ta#Body") != std::string::npos);
        CHECK(logs.contains(core::log_level::ERR, "assets://robot.ta#Body"));

        // Uuids are never rewritten for the user: the copy's meta is as it was written.
        CHECK(fixture.fileSystem->read_text_file("assets/robot2.ta.meta").value() == metaText);

        // Taking the repeated entry out of that meta is the repair the error names: the next import gives the
        // copy's sub-asset a uuid of its own.
        copied.subAssets.clear();
        CONJURE_REQUIRE_OK(write_asset_meta(*fixture.fileSystem, "assets/robot2.ta.meta", copied));
        report = fixture.database->import(std::vector<asset_id>{copy}, fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().sourcesImported == 1);
        const std::optional<asset_id> copyBody = fixture.database->find_by_path("assets://robot2.ta#Body");
        REQUIRE(copyBody.has_value());
        CHECK(*copyBody != body);
        CHECK(text_of(fixture.cache().read(*copyBody).value().payload) == "Body:second robot");
        CHECK(blob_bytes(fixture, body) == blobBefore);
    }

    TEST_CASE("regression - A9-4 two sources of one import that claim one sub-asset uuid: the first by path keeps it") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        fixture.write_source("robot.ta", "sub Body\nrobot");
        fixture.write_source("robot2.ta", "sub Body\nsecond robot");
        fixture.scan_and_import();
        const asset_id robot = fixture.id_of("robot.ta");
        const asset_id copy = fixture.id_of("robot2.ta");

        // Both metas list a sub-asset that neither source produces yet, under one uuid (the entry was copied from
        // one meta to the other), so no record says whose it is. Then both sources start to produce it.
        const asset_id shared = test_id(78);
        for (const std::string_view metaPath : {"assets/robot.ta.meta", "assets/robot2.ta.meta"}) {
            asset_meta meta = read_asset_meta(*fixture.fileSystem, metaPath).value();
            meta.subAssets.push_back(sub_asset_entry{"Head", shared});
            CONJURE_REQUIRE_OK(write_asset_meta(*fixture.fileSystem, metaPath, meta));
        }
        fixture.write_source("robot.ta", "sub Body\nsub Head\nrobot");
        fixture.write_source("robot2.ta", "sub Body\nsub Head\nsecond robot");

        // The request names the later path first: its order does not decide who keeps the uuid.
        const std::vector<asset_id> ids = {copy, robot};
        core::result<import_report> report = fixture.database->import(ids, fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().sourcesImported == 1);
        CHECK(fixture.database->find_by_path("assets://robot.ta#Head") == shared);
        CHECK_FALSE(fixture.database->find_by_path("assets://robot2.ta#Head").has_value());
        CHECK(text_of(fixture.cache().read(shared).value().payload) == "Head:robot");
        usize recordsOfShared = 0;
        for (const asset_record &record : fixture.database->records()) {
            recordsOfShared += record.id == shared ? 1u : 0u;
        }
        CHECK(recordsOfShared == 1);
        CHECK(fixture.database->find(robot)->status == asset_record_status::OK);
        CHECK(fixture.database->find(copy)->status == asset_record_status::IMPORT_FAILED);
        REQUIRE(report.value().failures.size() == 1);
        CHECK(report.value().failures[0].id == copy);
        CHECK(report.value().failures[0].message.find("assets://robot.ta#Head") != std::string::npos);

        // The refused source kept what its last good import produced.
        CHECK(text_of(fixture.cache().read(copy).value().payload) == "second robot");
    }

    TEST_CASE("regression - A9-4 a meta that repeats a uuid among its own sub-assets is not imported") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        fixture.write_source("robot.ta", "sub Body\nsub Head\nrobot");
        CONJURE_REQUIRE_OK(fixture.database->scan());
        const asset_id robot = fixture.id_of("robot.ta");
        asset_meta meta = fixture.database->read_meta(robot).value();
        std::string_view named = {};

        SUBCASE("two sub-assets share one uuid") {
            meta.subAssets = {sub_asset_entry{"Body", test_id(80)}, sub_asset_entry{"Head", test_id(80)}};
            named = "'Body' and 'Head'";
        }
        SUBCASE("a sub-asset has the uuid of the asset itself") {
            meta.subAssets = {sub_asset_entry{"Body", robot}};
            named = "'Body'";
        }
        CONJURE_REQUIRE_OK(write_asset_meta(*fixture.fileSystem, "assets/robot.ta.meta", meta));
        core::result<import_report> report = fixture.database->import(std::vector<asset_id>{robot}, fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().sourcesImported == 0);
        CHECK(fixture.database->find(robot)->status == asset_record_status::IMPORT_FAILED);
        CHECK_FALSE(fixture.cache().contains(robot));
        CHECK_FALSE(fixture.cache().contains(test_id(80)));
        REQUIRE(report.value().failures.size() == 1);
        CHECK(report.value().failures[0].message.find(named) != std::string::npos);
    }

    TEST_CASE("regression - A9-5 an import whose second cached file cannot be written keeps every previous file") {
        using operation = probe_file_system::operation;
        pipeline_fixture fixture(PROBED_DATABASE);
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        const rewritten_robot robot = import_then_rewrite_robot(fixture);

        // The disk fills up while the second of the source's three cached files is written.
        fixture.probe.fail_call(operation::WRITE_FILE, ".cab.tmp", 2);
        CONJURE_REQUIRE_OK(fixture.database->scan());
        core::result<import_report> report = fixture.database->import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().sourcesFailed == 1);
        CHECK(blob_bytes(fixture, robot.robot) == robot.robotBlob);
        CHECK(blob_bytes(fixture, robot.body) == robot.bodyBlob);
        CHECK(blob_bytes(fixture, robot.head) == robot.headBlob);
        CHECK(temporaries_in_cache(fixture) == 0);
        CHECK(fixture.database->find(robot.robot)->status == asset_record_status::IMPORT_FAILED);
        CHECK(fixture.database->stale_ids() == std::vector<asset_id>{robot.robot});
        REQUIRE(report.value().failures.size() == 1);
        CHECK(report.value().failures[0].message.find("nothing was replaced") != std::string::npos);
    }

    TEST_CASE("regression - A9-5 a source whose cached files could not be written stays stale without a scan") {
        using operation = probe_file_system::operation;
        pipeline_fixture fixture(PROBED_DATABASE);
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        const rewritten_robot robot = import_then_rewrite_robot(fixture);

        // What hot reload does with a saved file: it imports it at once, with no scan in between.
        fixture.probe.fail_call(operation::WRITE_FILE, ".cab.tmp", 2);
        core::result<import_report> report =
          fixture.database->import(std::vector<asset_id>{robot.robot}, fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().sourcesFailed == 1);
        CHECK(fixture.database->stale_ids() == std::vector<asset_id>{robot.robot});

        fixture.probe.clear_failures();
        report = fixture.database->import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().sourcesImported == 1);
        check_robot_is_whole_at(fixture, robot, "v2");
        CHECK(fixture.database->stale_ids().empty());
    }

    TEST_CASE("regression - A9-5 the import after a failed one replaces every file") {
        using operation = probe_file_system::operation;
        pipeline_fixture fixture(PROBED_DATABASE);
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        const rewritten_robot robot = import_then_rewrite_robot(fixture);
        fixture.probe.fail_call(operation::WRITE_FILE, ".cab.tmp", 2);
        CONJURE_REQUIRE_OK(fixture.database->scan());
        core::result<import_report> report = fixture.database->import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        REQUIRE(report.value().sourcesFailed == 1);

        fixture.probe.clear_failures();
        report = fixture.database->import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().sourcesImported == 1);
        check_robot_is_whole_at(fixture, robot, "v2");
        CHECK(fixture.database->find(robot.robot)->status == asset_record_status::OK);
        CHECK(fixture.database->stale_ids().empty());
        CHECK(temporaries_in_cache(fixture) == 0);
    }

    TEST_CASE("regression - A9-5 a replace that stops halfway reports how far it got and keeps new sub-asset ids") {
        using operation = probe_file_system::operation;
        pipeline_fixture fixture(PROBED_DATABASE);
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        fixture.write_source("robot.ta", "sub Body\nv1");
        fixture.scan_and_import();
        const asset_id robot = fixture.id_of("robot.ta");
        const asset_id body = fixture.database->find_by_path("assets://robot.ta#Body").value();
        const std::vector<std::byte> robotBlob = blob_bytes(fixture, robot);

        // The new version has a sub-asset the meta does not know yet. All three cached files are written, and the
        // second of the three replacements fails (their order: Body, Tail, then the primary).
        fixture.write_source("robot.ta", "sub Body\nsub Tail\nv2");
        fixture.probe.fail_call(operation::RENAME, ".cab", 2);
        CONJURE_REQUIRE_OK(fixture.database->scan());
        core::result<import_report> report = fixture.database->import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().sourcesFailed == 1);
        CHECK(blob_bytes(fixture, robot) == robotBlob);
        CHECK(text_of(fixture.cache().read(body).value().payload) == "Body:v2");
        CHECK(temporaries_in_cache(fixture) == 0);
        CHECK(fixture.database->find(robot)->status == asset_record_status::IMPORT_FAILED);
        CHECK(fixture.database->stale_ids() == std::vector<asset_id>{robot});
        REQUIRE(report.value().failures.size() == 1);
        CHECK(report.value().failures[0].message.find("1 of 3") != std::string::npos);

        // Tail's cached file was not put in place, but the uuid this run gave it is in the meta, so the next import
        // writes the same file instead of giving Tail another uuid.
        const asset_meta meta = read_asset_meta(*fixture.fileSystem, "assets/robot.ta.meta").value();
        const sub_asset_entry *tail = meta.find_sub_asset("Tail");
        REQUIRE(tail != nullptr);
        const asset_id tailId = tail->id;
        CHECK_FALSE(fixture.database->find(tailId).has_value());
        CHECK_FALSE(fixture.cache().contains(tailId));

        fixture.probe.clear_failures();
        report = fixture.database->import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().sourcesImported == 1);
        CHECK(fixture.database->find_by_path("assets://robot.ta#Tail") == tailId);
        CHECK(text_of(fixture.cache().read(robot).value().payload) == "v2");
        CHECK(text_of(fixture.cache().read(body).value().payload) == "Body:v2");
        REQUIRE(fixture.cache().contains(tailId));
        CHECK(text_of(fixture.cache().read(tailId).value().payload) == "Tail:v2");
        CHECK(fixture.database->stale_ids().empty());
    }
}
