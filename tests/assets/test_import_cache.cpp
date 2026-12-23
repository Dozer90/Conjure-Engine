#include "conjure/testing/doctest.h"
#include "conjure/testing/log_capture.h"
#include "assets_test_support.h"

#include "conjure/assets/asset_cache.h"
#include "conjure/assets/asset_cooker.h"
#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/assets/asset_pack.h"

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

    /// <summary>
    /// Where the A9-4 cases start: robot.ta with the sub-asset Body, imported, and what its cached mesh and
    /// record were then.
    /// </summary>
    struct imported_robot {
        asset_id robot = {};
        asset_id body = {};
        asset_record bodyRecord = {};
        std::vector<std::byte> bodyBlob = {};
    };

    imported_robot import_robot(pipeline_fixture &fixture) {
        fixture.write_source("robot.ta", "sub Body\nrobot");
        fixture.scan_and_import();
        imported_robot result = {};
        result.robot = fixture.id_of("robot.ta");
        result.body = fixture.database->find_by_path("assets://robot.ta#Body").value();
        result.bodyRecord = fixture.database->find(result.body).value();
        result.bodyBlob = blob_bytes(fixture, result.body);
        return result;
    }

    /// <summary>
    /// A person copies robot.ta and its meta by hand and changes only the top uuid: the copy's meta still gives
    /// its Body the uuid of the original's. Nothing is scanned. The copy's uuid is test_id(77).
    /// </summary>
    void write_copy_of_robot(pipeline_fixture &fixture, const imported_robot &original, std::string_view copyName) {
        asset_meta copied = fixture.database->read_meta(original.robot).value();
        copied.id = test_id(77);
        fixture.write_source(copyName, "sub Body\nsecond robot");
        const std::string metaPath = "assets/" + std::string(copyName) + ".meta";
        CONJURE_REQUIRE_OK(write_asset_meta(*fixture.fileSystem, metaPath, copied));
    }

    /// <summary>
    /// The original is away for one start (deleted by mistake, or another branch checked out) while a refused
    /// copy of it, robot2.ta, is in the project: nothing has the uuid of its Body then, so the copy takes it.
    /// Returns the copy's uuid.
    /// </summary>
    asset_id copy_takes_body_while_robot_is_away(pipeline_fixture &fixture, const imported_robot &original) {
        write_copy_of_robot(fixture, original, "robot2.ta");
        fixture.scan_and_import();
        const asset_id copy = test_id(77);
        REQUIRE(fixture.database->status_of(copy) == std::optional(asset_record_status::IMPORT_FAILED));
        CONJURE_REQUIRE_OK(fixture.fileSystem->remove("assets/robot.ta"));
        CONJURE_REQUIRE_OK(fixture.fileSystem->remove("assets/robot.ta.meta"));
        fixture.scan_and_import();
        REQUIRE(fixture.database->status_of(copy) == std::optional(asset_record_status::OK));
        REQUIRE(fixture.database->find(original.body)->parentId == copy);
        return copy;
    }

    /// <summary>
    /// The next start of the editor: 'restarted' reads the snapshot the fixture's database last wrote.
    /// </summary>
    void open_as_next_start(asset_database &restarted) {
        CONJURE_REQUIRE_OK(restarted.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(restarted.add_mount("engine", "engine"));
        CONJURE_REQUIRE_OK(restarted.open(".conjure/cache", "test"));
    }

    /// <summary>
    /// The original still has its Body: the record under it and the cached file, byte for byte.
    /// </summary>
    void check_robot_keeps_its_body(
      const pipeline_fixture &fixture,
      const asset_database &database,
      const imported_robot &original
    ) {
        const std::optional<asset_record> body = database.find(original.body);
        REQUIRE(body.has_value());
        CHECK(body->parentId == original.robot);
        CHECK(body->relativePath == "robot.ta");
        CHECK(body->status == asset_record_status::OK);
        CHECK(body->payloadHash == original.bodyRecord.payloadHash);
        CHECK(body->sourceHash == original.bodyRecord.sourceHash);
        CHECK(database.find_by_path("assets://robot.ta#Body") == std::optional<asset_id>(original.body));
        CHECK(database.status_of(original.robot) == std::optional(asset_record_status::OK));
        CHECK_FALSE(database.is_stale(original.robot));
        REQUIRE(fixture.cache().contains(original.body));
        CHECK(blob_bytes(fixture, original.body) == original.bodyBlob);
    }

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

    TEST_CASE("regression - an import gives the record the size and write time of the bytes it read") {
        using operation = probe_file_system::operation;
        pipeline_fixture fixture(PROBED_DATABASE);
        fixture.write_source("prop.ta", "first");
        fixture.write_source("robot.ta", "sub Body\nrobot");
        fixture.scan_and_import();
        const asset_id prop = fixture.id_of("prop.ta");
        const asset_id robot = fixture.id_of("robot.ta");
        const auto matches_file = [&fixture](const asset_id &id, std::string_view filePath) {
            const core::result<core::vfs::file_stat> stat = fixture.fileSystem->stat(filePath);
            const std::optional<asset_record> record = fixture.database->find(id);
            return stat.has_value() && record.has_value() && record->sourceSize == stat.value().size &&
              record->sourceWriteTime == static_cast<i64>(stat.value().writeTimeNanoseconds);
        };
        REQUIRE(matches_file(prop, "assets/prop.ta"));

        // The sources are saved again and imported without a scan, as hot reload and the editor's import do.
        fixture.write_source("prop.ta", "second, and longer");
        fixture.write_source("robot.ta", "sub Body\nanother robot");
        const std::vector<asset_id> asked = {prop, robot};
        core::result<import_report> report = fixture.database->import(asked, fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        REQUIRE(report.value().sourcesImported == 2);
        CHECK(matches_file(prop, "assets/prop.ta"));
        CHECK(matches_file(robot, "assets/robot.ta"));
        const std::optional<asset_id> body = fixture.database->find_by_path("assets://robot.ta#Body");
        REQUIRE(body.has_value());
        CHECK(matches_file(*body, "assets/robot.ta"));

        SUBCASE("the next scan takes the records at their word and reads neither source again") {
            fixture.probe.reset_counts();
            CONJURE_REQUIRE_OK(fixture.database->scan());
            CHECK(fixture.probe.count(operation::READ_FILE, "assets/prop.ta") == 0);
            CHECK(fixture.probe.count(operation::READ_FILE, "assets/robot.ta") == 0);
            CHECK(fixture.database->stale_ids().empty());
        }
        SUBCASE("an import whose cached files could not be written records them too") {
            fixture.write_source("robot.ta", "sub Body\na third robot");
            fixture.probe.fail_call(operation::WRITE_FILE, ".cab.tmp", 1);
            conjure::testing::log_capture logs = {};
            logs.allow_errors();
            report = fixture.database->import(std::span<const asset_id>(&robot, 1), fixture.jobs);
            CONJURE_REQUIRE_OK(report);
            REQUIRE(report.value().sourcesFailed == 1);
            CHECK(matches_file(robot, "assets/robot.ta"));
            CHECK(matches_file(*body, "assets/robot.ta"));
            CHECK(fixture.database->stale_ids() == std::vector<asset_id>{robot});   // the import is still owed
        }
    }

    TEST_CASE("regression - a source put back with its old write time after an import is stale at the next scan") {
        pipeline_fixture fixture = {};
        fixture.write_source("prop.ta", "first");
        fixture.scan_and_import();
        const asset_id prop = fixture.id_of("prop.ta");

        // The first version is kept aside (a move keeps a file's write time). An edit is saved in its place and
        // imported without a scan, as hot reload and the editor's import do.
        CONJURE_REQUIRE_OK(fixture.fileSystem->create_directories("kept"));
        CONJURE_REQUIRE_OK(fixture.fileSystem->rename("assets/prop.ta", "kept/prop.ta"));
        fixture.write_source("prop.ta", "an edit");
        core::result<import_report> report = fixture.database->import(
          std::span<const asset_id>(&prop, 1),
          fixture.jobs
        );
        CONJURE_REQUIRE_OK(report);
        REQUIRE(report.value().sourcesImported == 1);

        // The editor is closed and the first version put back. The cached file is the edit's, so the next start
        // has to import the source: its size and write time are those of the scan before the edit.
        CONJURE_REQUIRE_OK(fixture.fileSystem->rename("kept/prop.ta", "assets/prop.ta"));
        CONJURE_REQUIRE_OK(fixture.database->scan());
        CHECK(fixture.database->stale_ids() == std::vector<asset_id>{prop});
        report = fixture.database->import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        CHECK(text_of(fixture.cache().read(prop).value().payload) == "first");
    }

    TEST_CASE("regression - A9-6 a cached blob cut short is stale at the next scan and re-imported") {
        pipeline_fixture fixture = {};
        fixture.write_source("a.ta", "A");
        fixture.scan_and_import();
        const asset_id id = fixture.id_of("a.ta");
        const std::string path = fixture.cache().blob_path(id);
        core::result<std::vector<std::byte>> bytes = fixture.fileSystem->read_file(path);
        CONJURE_REQUIRE_OK(bytes);
        bytes.value().pop_back();   // the header is whole: a crash or a partial sync lost the end of the file
        CONJURE_REQUIRE_OK(fixture.fileSystem->write_file(path, bytes.value()));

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

        // The copy is refused before anything of it is written, and the error names the asset the uuid belongs to.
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

    TEST_CASE("regression - A9-4 a copy that sorts before the original does not take its sub-asset at the next start") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        const imported_robot original = import_robot(fixture);

        // The copy was made while the editor was closed, with the name a file manager gives one. It sorts before
        // "robot.ta", so the scan reads its meta first.
        write_copy_of_robot(fixture, original, "robot - Copy.ta");
        CONJURE_REQUIRE_OK(fixture.database->scan());
        core::result<import_report> report = fixture.database->import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        const asset_id copy = fixture.id_of("robot - Copy.ta");
        REQUIRE(copy == test_id(77));

        // The uuid stays with the asset that had it. The copy is the one refused, and it says whose the uuid is.
        check_robot_keeps_its_body(fixture, *fixture.database, original);
        CHECK_FALSE(fixture.database->find_by_path("assets://robot - Copy.ta#Body").has_value());
        CHECK(report.value().sourcesImported == 0);
        CHECK(report.value().sourcesFailed == 1);
        CHECK(fixture.database->find(copy)->status == asset_record_status::IMPORT_FAILED);
        REQUIRE(report.value().failures.size() == 1);
        CHECK(report.value().failures[0].id == copy);
        CHECK(report.value().failures[0].message.find("assets://robot.ta#Body") != std::string::npos);
        CHECK(logs.contains(core::log_level::WARN, "of assets://robot.ta#Body; excluded"));   // the scan names it

        // Deleting the copy removes nothing of the original, now and after another start.
        CONJURE_REQUIRE_OK(fixture.database->delete_asset(copy));
        check_robot_keeps_its_body(fixture, *fixture.database, original);
        fixture.scan_and_import();
        check_robot_keeps_its_body(fixture, *fixture.database, original);
        CHECK(fixture.database->record_count() == 2);
    }

    TEST_CASE("regression - A9-4 a copy refused while the editor runs is refused again after a restart") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        const imported_robot original = import_robot(fixture);

        write_copy_of_robot(fixture, original, "robot - Copy.ta");
        core::result<asset_id> added = fixture.database->add_file("assets://robot - Copy.ta");
        CONJURE_REQUIRE_OK(added);
        core::result<import_report> report =
          fixture.database->import(std::vector<asset_id>{added.value()}, fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().sourcesFailed == 1);
        check_robot_keeps_its_body(fixture, *fixture.database, original);

        // The next start: a database opened from the snapshot scans and imports what is stale.
        asset_database restarted(*fixture.fileSystem, fixture.importers, fixture.manager->types(), &fixture.jobs);
        CONJURE_REQUIRE_OK(restarted.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(restarted.add_mount("engine", "engine"));
        CONJURE_REQUIRE_OK(restarted.open(".conjure/cache", "test"));
        CONJURE_REQUIRE_OK(restarted.scan());
        report = restarted.import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().sourcesImported == 0);
        CHECK(report.value().sourcesFailed == 1);
        REQUIRE(report.value().failures.size() == 1);
        CHECK(report.value().failures[0].id == added.value());
        check_robot_keeps_its_body(fixture, restarted, original);
        CHECK_FALSE(restarted.find_by_path("assets://robot - Copy.ta#Body").has_value());
    }

    TEST_CASE("regression - A9-4 a restored meta takes its sub-asset back from the record of the lost source") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        const imported_robot original = import_robot(fixture);
        const std::string metaText = fixture.fileSystem->read_text_file("assets/robot.ta.meta").value();

        // The meta is lost (not committed, say). The next start gives the model a new meta and a new uuid, and
        // the records of the old uuid stay as missing.
        CONJURE_REQUIRE_OK(fixture.fileSystem->remove("assets/robot.ta.meta"));
        CONJURE_REQUIRE_OK(fixture.database->scan());
        const asset_id fresh = fixture.id_of("robot.ta");
        REQUIRE(fresh != original.robot);
        REQUIRE(fixture.database->status_of(original.body) == std::optional(asset_record_status::MISSING_SOURCE));

        // The meta comes back from version control and the model is saved again. No other asset has the uuid of
        // Body, so the import is not refused: the model takes its sub-asset's record back.
        CONJURE_REQUIRE_OK(fixture.fileSystem->write_file("assets/robot.ta.meta", bytes_of(metaText)));
        fixture.write_source("robot.ta", "sub Body\nrobot, saved again");
        core::result<import_report> report = fixture.database->import(std::vector<asset_id>{fresh}, fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().sourcesImported == 1);
        CHECK(report.value().sourcesFailed == 0);
        const std::optional<asset_record> body = fixture.database->find(original.body);
        REQUIRE(body.has_value());
        CHECK(body->parentId == fresh);
        CHECK(body->status == asset_record_status::OK);
        CHECK(fixture.database->find_by_path("assets://robot.ta#Body") == std::optional<asset_id>(original.body));
        CHECK(text_of(fixture.cache().read(original.body).value().payload) == "Body:robot, saved again");
        usize recordsOfBody = 0;
        for (const asset_record &record : fixture.database->records()) {
            recordsOfBody += record.id == original.body ? 1u : 0u;
        }
        CHECK(recordsOfBody == 1);
    }

    TEST_CASE("regression - A9-4 two sources that share a sub-asset entry neither produces are imported together") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        // robot.ta once produced Old and no longer does. A meta is append-only, so it keeps the uuid.
        fixture.write_source("robot.ta", "sub Body\nsub Old\nrobot");
        fixture.scan_and_import();
        const asset_id robot = fixture.id_of("robot.ta");
        const asset_id old = fixture.database->find_by_path("assets://robot.ta#Old").value();
        fixture.write_source("robot.ta", "sub Body\nrobot without Old");
        fixture.scan_and_import();
        REQUIRE_FALSE(fixture.database->find(old).has_value());

        // A copy with its own top uuid and without the Body entry, but still with the unused entry of Old.
        asset_meta copied = fixture.database->read_meta(robot).value();
        copied.id = test_id(77);
        std::erase_if(copied.subAssets, [](const sub_asset_entry &sub) {
            return sub.subPath == "Body";
        });
        REQUIRE(copied.subAssets.size() == 1);
        fixture.write_source("robot2.ta", "sub Body\nsecond robot");
        CONJURE_REQUIRE_OK(write_asset_meta(*fixture.fileSystem, "assets/robot2.ta.meta", copied));
        fixture.scan_and_import();
        const asset_id copy = fixture.id_of("robot2.ta");
        REQUIRE(fixture.database->status_of(copy) == std::optional(asset_record_status::OK));

        // Both are stale in one import. Neither writes anything under the shared uuid, so neither is refused.
        fixture.write_source("robot.ta", "sub Body\nrobot, edited");
        fixture.write_source("robot2.ta", "sub Body\nsecond robot, edited");
        CONJURE_REQUIRE_OK(fixture.database->scan());
        core::result<import_report> report = fixture.database->import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().sourcesImported == 2);
        CHECK(report.value().sourcesFailed == 0);
        CHECK(fixture.database->status_of(robot) == std::optional(asset_record_status::OK));
        CHECK(fixture.database->status_of(copy) == std::optional(asset_record_status::OK));
        CHECK_FALSE(fixture.cache().contains(old));
    }

    TEST_CASE("regression - A9-4 a sub-asset uuid that another meta holds without a record is not given away") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        const imported_robot original = import_robot(fixture);
        // The original stops producing Body: no record and no cached file, but its meta keeps the uuid for the
        // day the model has a Body again.
        fixture.write_source("robot.ta", "robot without a body");
        fixture.scan_and_import();
        REQUIRE_FALSE(fixture.database->find(original.body).has_value());
        REQUIRE_FALSE(fixture.cache().contains(original.body));

        // A copy whose meta still lists that uuid, and which does produce Body.
        write_copy_of_robot(fixture, original, "robot2.ta");
        CONJURE_REQUIRE_OK(fixture.database->scan());
        core::result<import_report> report = fixture.database->import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        const asset_id copy = fixture.id_of("robot2.ta");
        CHECK(report.value().sourcesImported == 0);
        CHECK(report.value().sourcesFailed == 1);
        REQUIRE(report.value().failures.size() == 1);
        CHECK(report.value().failures[0].id == copy);
        CHECK(report.value().failures[0].message.find("assets://robot.ta#Body") != std::string::npos);
        CHECK_FALSE(fixture.database->find(original.body).has_value());
        CHECK_FALSE(fixture.cache().contains(original.body));

        // Another start changes nothing, and no cached file was written that a later import would delete.
        CONJURE_REQUIRE_OK(fixture.database->scan());
        report = fixture.database->import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().sourcesFailed == 1);
        CHECK(fixture.database->status_of(original.robot) == std::optional(asset_record_status::OK));
        CHECK_FALSE(fixture.cache().contains(original.body));

        // The original gets its Body back under the uuid its meta kept.
        fixture.write_source("robot.ta", "sub Body\nrobot with a body again");
        fixture.scan_and_import();
        CHECK(fixture.database->find_by_path("assets://robot.ta#Body") == std::optional<asset_id>(original.body));
        CHECK(text_of(fixture.cache().read(original.body).value().payload) == "Body:robot with a body again");
    }

    TEST_CASE("regression - A9-4 a copy does not take the sub-asset of an original moved while the editor was closed") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        const imported_robot original = import_robot(fixture);
        write_copy_of_robot(fixture, original, "a copy.ta");
        fixture.scan_and_import();
        REQUIRE(fixture.database->status_of(test_id(77)) == std::optional(asset_record_status::IMPORT_FAILED));

        // The original and its meta are moved to a folder in a file manager. The refused copy is still there, and
        // its path is the first one the next scan reads.
        const std::string source = fixture.fileSystem->read_text_file("assets/robot.ta").value();
        const std::string meta = fixture.fileSystem->read_text_file("assets/robot.ta.meta").value();
        CONJURE_REQUIRE_OK(fixture.fileSystem->remove("assets/robot.ta"));
        CONJURE_REQUIRE_OK(fixture.fileSystem->remove("assets/robot.ta.meta"));
        fixture.write_source("models/robot.ta", source);
        CONJURE_REQUIRE_OK(fixture.fileSystem->write_file("assets/models/robot.ta.meta", bytes_of(meta)));
        CONJURE_REQUIRE_OK(fixture.database->scan());
        core::result<import_report> report = fixture.database->import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(report);

        // The uuid went with the original. The copy is refused as before.
        const std::optional<asset_record> body = fixture.database->find(original.body);
        REQUIRE(body.has_value());
        CHECK(body->parentId == original.robot);
        CHECK(body->relativePath == "models/robot.ta");
        CHECK(body->status == asset_record_status::OK);
        CHECK(fixture.database->find_by_path("assets://models/robot.ta") == std::optional<asset_id>(original.robot));
        CHECK(text_of(fixture.cache().read(original.body).value().payload) == "Body:robot");
        CHECK_FALSE(fixture.database->find_by_path("assets://a copy.ta#Body").has_value());
        CHECK(fixture.database->status_of(test_id(77)) == std::optional(asset_record_status::IMPORT_FAILED));
        REQUIRE(report.value().failures.size() == 1);
        CHECK(report.value().failures[0].message.find("assets://models/robot.ta#Body") != std::string::npos);
    }

    TEST_CASE("regression - A9-4 a source that comes back is told that a copy has taken its sub-asset uuid") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        const imported_robot original = import_robot(fixture);
        const std::string source = fixture.fileSystem->read_text_file("assets/robot.ta").value();
        const std::string meta = fixture.fileSystem->read_text_file("assets/robot.ta.meta").value();
        write_copy_of_robot(fixture, original, "robot2.ta");
        fixture.scan_and_import();
        const asset_id copy = test_id(77);
        REQUIRE(fixture.database->status_of(copy) == std::optional(asset_record_status::IMPORT_FAILED));

        // The original is deleted in a file manager. Nothing has the uuid of its Body now, so the copy's next
        // import takes it, with the record.
        CONJURE_REQUIRE_OK(fixture.fileSystem->remove("assets/robot.ta"));
        CONJURE_REQUIRE_OK(fixture.fileSystem->remove("assets/robot.ta.meta"));
        fixture.scan_and_import();
        REQUIRE(fixture.database->status_of(copy) == std::optional(asset_record_status::OK));
        REQUIRE(fixture.database->find(original.body)->parentId == copy);
        REQUIRE(text_of(fixture.cache().read(original.body).value().payload) == "Body:second robot");

        // The delete is undone, byte for byte. The uuid stays where it is: the copy's cached file is not written
        // over. The original's own cached file is still good, so nothing but this would import it. It is
        // imported, refused, and the error says who has the uuid.
        fixture.write_source("robot.ta", source);
        CONJURE_REQUIRE_OK(fixture.fileSystem->write_file("assets/robot.ta.meta", bytes_of(meta)));
        CONJURE_REQUIRE_OK(fixture.database->scan());
        CHECK(fixture.database->is_stale(original.robot));
        core::result<import_report> report = fixture.database->import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().sourcesImported == 0);
        REQUIRE(report.value().failures.size() == 1);
        CHECK(report.value().failures[0].id == original.robot);
        CHECK(report.value().failures[0].message.find("assets://robot2.ta#Body") != std::string::npos);
        CHECK(fixture.database->status_of(original.robot) == std::optional(asset_record_status::IMPORT_FAILED));
        CHECK(fixture.database->find(original.body)->parentId == copy);
        CHECK(text_of(fixture.cache().read(original.body).value().payload) == "Body:second robot");

        // Told once: the next start does not import it again while nothing changes.
        CONJURE_REQUIRE_OK(fixture.database->scan());
        CHECK(fixture.database->stale_ids().empty());
    }

    TEST_CASE("regression - A9-4 on a fresh clone the shorter path keeps a shared sub-asset uuid, the other is told") {
        // No snapshot and no cache say whose the uuid was. A copy nearly always has the longer name, so the
        // shorter path keeps the uuid, although "robot - Copy.ta" sorts first. The other one is told.
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        for (const std::string_view name : {"robot - Copy.ta", "robot.ta"}) {
            asset_meta meta = {};
            meta.id = name == "robot.ta" ? test_id(70) : test_id(77);
            meta.importerId = std::string(test_importer::ID);
            meta.importerVersion = 1;
            meta.subAssets = {sub_asset_entry{"Body", test_id(71)}};
            fixture.write_source(name, "sub Body\n" + std::string(name));
            CONJURE_REQUIRE_OK(write_asset_meta(*fixture.fileSystem, "assets/" + std::string(name) + ".meta", meta));
        }
        CONJURE_REQUIRE_OK(fixture.database->scan());
        core::result<import_report> report = fixture.database->import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().sourcesImported == 1);
        CHECK(report.value().sourcesFailed == 1);
        const std::optional<asset_id> kept = fixture.database->find_by_path("assets://robot.ta#Body");
        CHECK(kept == std::optional<asset_id>(test_id(71)));
        CHECK_FALSE(fixture.database->find_by_path("assets://robot - Copy.ta#Body").has_value());
        CHECK(text_of(fixture.cache().read(test_id(71)).value().payload) == "Body:robot.ta");
        REQUIRE(report.value().failures.size() == 1);
        CHECK(report.value().failures[0].id == test_id(77));
        CHECK(report.value().failures[0].message.find("assets://robot.ta#Body") != std::string::npos);
        // The text never sends the user to the original's meta without saying which asset is meant, and it
        // says that an edited meta needs an import.
        CHECK(report.value().failures[0].message.find("If this asset is the copy") != std::string::npos);
        CHECK(report.value().failures[0].message.find("reimport the copy") != std::string::npos);

        // Who is asked first does not order the table: its records are in path order as before.
        const std::vector<asset_record> records = fixture.database->records();
        REQUIRE(records.size() == 3);
        CHECK(records[0].relativePath == "robot - Copy.ta");
        CHECK(records[1].relativePath == "robot.ta");
        CHECK(records[1].subPath.empty());
        CHECK(records[2].subPath == "Body");
    }

    TEST_CASE("regression - A9-4 between two sources of one import the shorter path keeps a shared sub-asset uuid") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        fixture.write_source("robot.ta", "sub Body\nrobot");
        fixture.write_source("robot - Copy.ta", "sub Body\nsecond robot");
        fixture.scan_and_import();
        const asset_id robot = fixture.id_of("robot.ta");
        const asset_id copy = fixture.id_of("robot - Copy.ta");

        // As in the case with robot2.ta above: both metas get an entry under one uuid that no record knows, and
        // both sources start to produce it. Here the copy's path sorts first, and still does not win.
        const asset_id shared = test_id(78);
        for (const std::string_view metaPath : {"assets/robot.ta.meta", "assets/robot - Copy.ta.meta"}) {
            asset_meta meta = read_asset_meta(*fixture.fileSystem, metaPath).value();
            meta.subAssets.push_back(sub_asset_entry{"Head", shared});
            CONJURE_REQUIRE_OK(write_asset_meta(*fixture.fileSystem, metaPath, meta));
        }
        fixture.write_source("robot.ta", "sub Body\nsub Head\nrobot");
        fixture.write_source("robot - Copy.ta", "sub Body\nsub Head\nsecond robot");
        const std::vector<asset_id> ids = {copy, robot};
        core::result<import_report> report = fixture.database->import(ids, fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().sourcesImported == 1);
        CHECK(fixture.database->find_by_path("assets://robot.ta#Head") == shared);
        CHECK_FALSE(fixture.database->find_by_path("assets://robot - Copy.ta#Head").has_value());
        CHECK(text_of(fixture.cache().read(shared).value().payload) == "Head:robot");
        REQUIRE(report.value().failures.size() == 1);
        CHECK(report.value().failures[0].id == copy);
    }

    TEST_CASE("regression - A9-4 a source refused for a uuid is imported again once the copy that had it is deleted") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        const imported_robot original = import_robot(fixture);
        const std::string source = fixture.fileSystem->read_text_file("assets/robot.ta").value();
        const std::string meta = fixture.fileSystem->read_text_file("assets/robot.ta.meta").value();
        const asset_id copy = copy_takes_body_while_robot_is_away(fixture, original);

        // The original is back and is told that the copy has the uuid: IMPORT_FAILED, and not stale.
        fixture.write_source("robot.ta", source);
        CONJURE_REQUIRE_OK(fixture.fileSystem->write_file("assets/robot.ta.meta", bytes_of(meta)));
        fixture.scan_and_import();
        REQUIRE(fixture.database->status_of(original.robot) == std::optional(asset_record_status::IMPORT_FAILED));
        REQUIRE_FALSE(fixture.database->is_stale(original.robot));

        // The user deletes the copy. The record and the cached file under the uuid were the copy's.
        SUBCASE("in the editor") {
            CONJURE_REQUIRE_OK(fixture.database->delete_asset(copy));
            REQUIRE_FALSE(fixture.database->find(original.body).has_value());
            REQUIRE_FALSE(fixture.cache().contains(original.body));
        }
        SUBCASE("in a file manager while the editor is closed") {
            CONJURE_REQUIRE_OK(fixture.fileSystem->remove("assets/robot2.ta"));
            CONJURE_REQUIRE_OK(fixture.fileSystem->remove("assets/robot2.ta.meta"));
        }

        // The next start: nothing is in the way any more, so the original is imported and has its Body again.
        // Its own cached file was still good, so only the scan can ask for this import.
        CONJURE_REQUIRE_OK(fixture.database->scan());
        core::result<import_report> report = fixture.database->import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().sourcesImported == 1);
        CHECK(report.value().sourcesFailed == 0);
        check_robot_keeps_its_body(fixture, *fixture.database, original);

        // Imported once: the mark that asked for it is gone with the import.
        report = fixture.database->import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().sourcesImported == 0);
        CONJURE_REQUIRE_OK(fixture.database->scan());
        CHECK(fixture.database->stale_ids().empty());
    }

    TEST_CASE("regression - A9-4 a source refused for a uuid is imported again once the copy's meta is repaired") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        const imported_robot original = import_robot(fixture);
        const std::string source = fixture.fileSystem->read_text_file("assets/robot.ta").value();
        const std::string meta = fixture.fileSystem->read_text_file("assets/robot.ta.meta").value();
        const asset_id copy = copy_takes_body_while_robot_is_away(fixture, original);
        fixture.write_source("robot.ta", source);
        CONJURE_REQUIRE_OK(fixture.fileSystem->write_file("assets/robot.ta.meta", bytes_of(meta)));
        fixture.scan_and_import();
        REQUIRE(fixture.database->status_of(original.robot) == std::optional(asset_record_status::IMPORT_FAILED));

        // The user does what the refusal says: the entry is removed from the copy's meta and the copy is
        // imported again. Its Body gets a uuid of its own, and the record and cached file under the shared
        // uuid, which were the copy's, go.
        asset_meta repaired = read_asset_meta(*fixture.fileSystem, "assets/robot2.ta.meta").value();
        repaired.subAssets.clear();
        CONJURE_REQUIRE_OK(write_asset_meta(*fixture.fileSystem, "assets/robot2.ta.meta", repaired));
        core::result<import_report> report = fixture.database->import(std::vector<asset_id>{copy}, fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        REQUIRE(report.value().sourcesImported == 1);
        const std::optional<asset_id> copyBody = fixture.database->find_by_path("assets://robot2.ta#Body");
        REQUIRE(copyBody.has_value());
        REQUIRE(*copyBody != original.body);
        REQUIRE_FALSE(fixture.database->find(original.body).has_value());

        // The next start gives the original its Body back, under the uuid that references to it use.
        CONJURE_REQUIRE_OK(fixture.database->scan());
        report = fixture.database->import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().sourcesImported == 1);
        CHECK(report.value().sourcesFailed == 0);
        check_robot_keeps_its_body(fixture, *fixture.database, original);
        CHECK(text_of(fixture.cache().read(*copyBody).value().payload) == "Body:second robot");
        CHECK(fixture.database->status_of(copy) == std::optional(asset_record_status::OK));
    }

    TEST_CASE("regression - A9-4 an export right after the copy is deleted in the editor reaches the refused source") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        const imported_robot original = import_robot(fixture);
        const std::string source = fixture.fileSystem->read_text_file("assets/robot.ta").value();
        const std::string meta = fixture.fileSystem->read_text_file("assets/robot.ta.meta").value();
        // A scene that names the mesh and not the model, as a converted model prefab does.
        fixture.write_source("scene.ta", "dep " + original.body.to_string() + "\nscene");
        fixture.scan_and_import();
        const asset_id scene = fixture.id_of("scene.ta");
        const asset_id copy = copy_takes_body_while_robot_is_away(fixture, original);
        fixture.write_source("robot.ta", source);
        CONJURE_REQUIRE_OK(fixture.fileSystem->write_file("assets/robot.ta.meta", bytes_of(meta)));
        fixture.scan_and_import();
        REQUIRE(fixture.database->status_of(original.robot) == std::optional(asset_record_status::IMPORT_FAILED));

        // The user deletes the copy in the editor and exports at once, with no start and no import in between.
        // The record and the cached file under the uuid were the copy's, so only the cook's own scan can lead
        // the export from the scene to the original.
        CONJURE_REQUIRE_OK(fixture.database->delete_asset(copy));
        REQUIRE_FALSE(fixture.database->find(original.body).has_value());
        REQUIRE_FALSE(fixture.cache().contains(original.body));
        asset_cooker cooker(*fixture.database, fixture.cache(), *fixture.fileSystem, fixture.jobs);
        cook_settings settings = {};
        settings.outputDirectory = "export";
        settings.roots = {scene};

        SUBCASE("the original is imported by the cook, and its sub-asset is in the pack") {
            core::result<cook_report> report = cooker.cook(settings);
            CONJURE_REQUIRE_OK(report);
            CHECK(report.value().failures.empty());
            CHECK(report.value().assetCount == 2);
            pack_reader reader = {};
            CONJURE_REQUIRE_OK(reader.open(*fixture.fileSystem, "export/content.cpak"));
            CHECK(reader.find(scene) != nullptr);
            REQUIRE(reader.find(original.body) != nullptr);
            CHECK(reader.name_of(*reader.find(original.body)) == "assets://robot.ta#Body");
            check_robot_keeps_its_body(fixture, *fixture.database, original);
        }
        SUBCASE("the original cannot be imported: the export fails and names it, instead of leaving it out") {
            fixture.write_source("robot.ta", "sub Body\nfail\nrobot");
            CONJURE_CHECK_ERROR(cooker.cook(settings), assets_error::IMPORT_FAILED);
            const cook_report &last = cooker.last_report();
            const auto names = [&last](std::string_view assetPath, std::string_view reason) {
                return std::any_of(last.failures.begin(), last.failures.end(), [&](const cook_failure &failure) {
                    return failure.assetPath == assetPath && failure.message.find(reason) != std::string::npos;
                });
            };
            CHECK(last.failures.size() == 2);   // the source, and the sub-asset that has no cached file
            CHECK(names("assets://robot.ta", "source asked to fail"));
            CHECK(names("assets://robot.ta#Body", "no blob"));
            CHECK_FALSE(fixture.fileSystem->exists("export/content.cpak"));
        }
    }

    TEST_CASE("regression - A9-4 a start that ends before its import still tells the source at the next start") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        const imported_robot original = import_robot(fixture);
        const std::string source = fixture.fileSystem->read_text_file("assets/robot.ta").value();
        const std::string meta = fixture.fileSystem->read_text_file("assets/robot.ta.meta").value();
        copy_takes_body_while_robot_is_away(fixture, original);
        fixture.write_source("robot.ta", source);
        CONJURE_REQUIRE_OK(fixture.fileSystem->write_file("assets/robot.ta.meta", bytes_of(meta)));

        // This start scans, and ends before its import (a crash in an importer, the editor closed).
        CONJURE_REQUIRE_OK(fixture.database->scan());
        REQUIRE(fixture.database->is_stale(original.robot));

        // The mark is not saved, so the snapshot must not say yet that all is well: the next start finds the
        // source again and tells it who has the uuid.
        asset_database restarted(*fixture.fileSystem, fixture.importers, fixture.manager->types(), &fixture.jobs);
        open_as_next_start(restarted);
        CONJURE_REQUIRE_OK(restarted.scan());
        CHECK(restarted.is_stale(original.robot));
        core::result<import_report> report = restarted.import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        REQUIRE(report.value().failures.size() == 1);
        CHECK(report.value().failures[0].id == original.robot);
        CHECK(report.value().failures[0].message.find("assets://robot2.ta#Body") != std::string::npos);

        // Told now, and the snapshot says so: a third start imports nothing.
        asset_database third(*fixture.fileSystem, fixture.importers, fixture.manager->types(), &fixture.jobs);
        open_as_next_start(third);
        CONJURE_REQUIRE_OK(third.scan());
        CHECK(third.stale_ids().empty());
    }

    TEST_CASE("regression - A9-4 a source waiting for an import no importer can do does not hold the snapshot back") {
        using operation = probe_file_system::operation;
        pipeline_fixture fixture(PROBED_DATABASE);
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        // Imported once, and its last import failed: the snapshot says IMPORT_FAILED, which every later start
        // takes as a reason to try the source again.
        fixture.write_source("prop.ta", "prop");
        fixture.scan_and_import();
        const asset_id prop = fixture.id_of("prop.ta");
        fixture.write_source("prop.ta", "fail\nprop");
        fixture.scan_and_import();
        REQUIRE(fixture.database->status_of(prop) == std::optional(asset_record_status::IMPORT_FAILED));

        // The plugin that brought its importer is not loaded at the next start. Nothing can import the source
        // now, so no import will write the snapshot later: the scan has to.
        importer_registry withoutThePlugin = {};
        asset_database restarted(fixture.probe, withoutThePlugin, fixture.manager->types(), &fixture.jobs);
        open_as_next_start(restarted);
        fixture.probe.reset_counts();
        CONJURE_REQUIRE_OK(restarted.scan());
        CHECK(restarted.status_of(prop) == std::optional(asset_record_status::NO_IMPORTER));
        CHECK(restarted.stale_ids().empty());
        CHECK(fixture.probe.count(operation::WRITE_FILE_ATOMIC, "db.bin") == 1);
    }

    TEST_CASE("regression - A9-4 an original whose meta cannot be read for one start keeps its sub-asset") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        const imported_robot original = import_robot(fixture);
        const std::string meta = fixture.fileSystem->read_text_file("assets/robot.ta.meta").value();
        write_copy_of_robot(fixture, original, "robot2.ta");
        fixture.scan_and_import();
        const asset_id copy = test_id(77);
        REQUIRE(fixture.database->status_of(copy) == std::optional(asset_record_status::IMPORT_FAILED));

        // A merge leaves its conflict markers in the original's meta, and the editor starts once like that.
        const std::string conflicted = "<<<<<<< ours\n" + meta + "=======\n" + meta + ">>>>>>> theirs\n";
        CONJURE_REQUIRE_OK(fixture.fileSystem->write_file("assets/robot.ta.meta", bytes_of(conflicted)));
        CONJURE_REQUIRE_OK(fixture.database->scan());
        REQUIRE(fixture.database->status_of(original.robot) == std::optional(asset_record_status::MISSING_SOURCE));
        core::result<import_report> report = fixture.database->import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(report);

        // The meta gave nothing away: the copy is refused as before, at the scan and at its import, and the
        // cached mesh is the original's.
        CHECK(report.value().sourcesImported == 0);
        CHECK(fixture.database->status_of(copy) == std::optional(asset_record_status::IMPORT_FAILED));
        CHECK_FALSE(fixture.database->find_by_path("assets://robot2.ta#Body").has_value());
        REQUIRE(fixture.database->find(original.body).has_value());
        CHECK(fixture.database->find(original.body)->parentId == original.robot);
        CHECK(blob_bytes(fixture, original.body) == original.bodyBlob);
        REQUIRE(report.value().failures.size() == 1);
        CHECK(report.value().failures[0].message.find("assets://robot.ta#Body") != std::string::npos);

        // The conflict is resolved. The original is as it was, and the copy is still the one refused.
        CONJURE_REQUIRE_OK(fixture.fileSystem->write_file("assets/robot.ta.meta", bytes_of(meta)));
        fixture.scan_and_import();
        check_robot_keeps_its_body(fixture, *fixture.database, original);
        CHECK(fixture.database->status_of(copy) == std::optional(asset_record_status::IMPORT_FAILED));
    }

    TEST_CASE("regression - A9-4 an original whose top uuid was edited by hand keeps its sub-asset") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        const imported_robot original = import_robot(fixture);
        // A copy with a shorter name, so the scan asks it first.
        write_copy_of_robot(fixture, original, "bot.ta");
        fixture.scan_and_import();
        const asset_id copy = test_id(77);
        REQUIRE(fixture.database->status_of(copy) == std::optional(asset_record_status::IMPORT_FAILED));

        // The scan refuses the edit and keeps the original's uuid, so the original is still the owner.
        asset_meta edited = fixture.database->read_meta(original.robot).value();
        edited.id = test_id(90);
        CONJURE_REQUIRE_OK(write_asset_meta(*fixture.fileSystem, "assets/robot.ta.meta", edited));
        fixture.scan_and_import();
        CHECK(logs.contains(core::log_level::ERR, "meta uuid changed"));
        check_robot_keeps_its_body(fixture, *fixture.database, original);
        CHECK_FALSE(fixture.database->find_by_path("assets://bot.ta#Body").has_value());
        CHECK(fixture.database->status_of(copy) == std::optional(asset_record_status::IMPORT_FAILED));
    }

    TEST_CASE("regression - A9-4 a copy added beside the record of a missing source gets no second record") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        const imported_robot original = import_robot(fixture);

        // The editor is open. The original is deleted in a file manager, and a copy with its meta is added.
        CONJURE_REQUIRE_OK(fixture.fileSystem->remove("assets/robot.ta"));
        CONJURE_REQUIRE_OK(fixture.database->mark_source_missing(original.robot));
        write_copy_of_robot(fixture, original, "robot2.ta");
        core::result<asset_id> added = fixture.database->add_file("assets://robot2.ta");
        CONJURE_REQUIRE_OK(added);
        const auto records_of_body = [&fixture, &original]() {
            usize count = 0;
            for (const asset_record &record : fixture.database->records()) {
                count += record.id == original.body ? 1u : 0u;
            }
            return count;
        };
        CHECK(records_of_body() == 1);
        CHECK(fixture.database->record_count() == 3);

        // The copy's import takes the record over, and that is the end of it: one import, not one at every
        // import_stale() until the next scan.
        core::result<import_report> report =
          fixture.database->import(std::vector<asset_id>{added.value()}, fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().sourcesImported == 1);
        CHECK(records_of_body() == 1);
        REQUIRE(fixture.database->find(original.body).has_value());
        CHECK(fixture.database->find(original.body)->parentId == added.value());
        CHECK(text_of(fixture.cache().read(original.body).value().payload) == "Body:second robot");
        CHECK_FALSE(fixture.database->is_stale(added.value()));
        report = fixture.database->import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().sourcesImported == 0);
    }

    TEST_CASE("regression - A9-4 an import notes the uuid its meta keeps, until the meta or the source lets go") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        const imported_robot original = import_robot(fixture);

        // The original stops producing Body and is imported with no scan: only this import can note that its
        // meta keeps the uuid.
        fixture.write_source("robot.ta", "robot without a body");
        CONJURE_REQUIRE_OK(fixture.database->import(std::vector<asset_id>{original.robot}, fixture.jobs));
        REQUIRE_FALSE(fixture.database->find(original.body).has_value());
        REQUIRE_FALSE(fixture.cache().contains(original.body));

        // A copy that produces Body is added in the same session. The uuid is not given away, at add_file(),
        // at an import, or when the copy's meta is written.
        write_copy_of_robot(fixture, original, "robot2.ta");
        core::result<asset_id> added = fixture.database->add_file("assets://robot2.ta");
        CONJURE_REQUIRE_OK(added);
        const std::vector<asset_id> copy = {added.value()};
        core::result<import_report> report = fixture.database->import(copy, fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().sourcesImported == 0);
        REQUIRE(report.value().failures.size() == 1);
        CHECK(report.value().failures[0].message.find("assets://robot.ta#Body") != std::string::npos);
        CHECK_FALSE(fixture.cache().contains(original.body));
        const asset_meta copyMeta = fixture.database->read_meta(added.value()).value();
        CONJURE_REQUIRE_OK(fixture.database->write_meta(added.value(), copyMeta));
        CHECK_FALSE(fixture.database->find(original.body).has_value());

        // A claim is as old as the import that noted it, so what is true now decides.
        SUBCASE("the original's meta gives the uuid up") {
            asset_meta meta = read_asset_meta(*fixture.fileSystem, "assets/robot.ta.meta").value();
            meta.subAssets.clear();
            CONJURE_REQUIRE_OK(write_asset_meta(*fixture.fileSystem, "assets/robot.ta.meta", meta));
        }
        SUBCASE("the original's source goes missing") {
            CONJURE_REQUIRE_OK(fixture.fileSystem->remove("assets/robot.ta"));
            CONJURE_REQUIRE_OK(fixture.database->mark_source_missing(original.robot));
        }
        report = fixture.database->import(copy, fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().sourcesImported == 1);
        REQUIRE(fixture.database->find(original.body).has_value());
        CHECK(fixture.database->find(original.body)->parentId == added.value());
        CHECK(text_of(fixture.cache().read(original.body).value().payload) == "Body:second robot");
    }

    TEST_CASE("regression - A9-4 a meta that repeats its own sub-asset uuid leaves an imported model usable") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        fixture.write_source("robot.ta", "sub Body\nsub Head\nrobot");
        fixture.scan_and_import();
        const asset_id robot = fixture.id_of("robot.ta");
        const asset_id body = fixture.database->find_by_path("assets://robot.ta#Body").value();

        // A merge by hand gives both entries one uuid. The uuid is still this asset's: no other source took
        // anything, so nothing asks for an import, and the model that was imported stays usable. The scan says
        // what is wrong, and an import that is asked for is refused (a case above).
        asset_meta meta = fixture.database->read_meta(robot).value();
        meta.subAssets = {sub_asset_entry{"Body", body}, sub_asset_entry{"Head", body}};
        CONJURE_REQUIRE_OK(write_asset_meta(*fixture.fileSystem, "assets/robot.ta.meta", meta));
        for (u32 start = 0; start < 2; ++start) {
            CAPTURE(start);
            CONJURE_REQUIRE_OK(fixture.database->scan());
            core::result<import_report> report = fixture.database->import_stale(fixture.jobs);
            CONJURE_REQUIRE_OK(report);
            CHECK(report.value().sourcesImported == 0);
            CHECK(report.value().sourcesFailed == 0);
            CHECK(fixture.database->status_of(robot) == std::optional(asset_record_status::OK));
            CHECK(fixture.database->find(body)->parentId == robot);
        }
        CHECK(logs.contains(core::log_level::WARN, "assets://robot.ta#Head duplicates uuid"));
    }

    TEST_CASE("regression - A9-4 a meta that lists one sub-asset entry twice is imported as if it listed it once") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        // A merge that kept both sides of one entry: the same sub path and the same uuid, twice. The engine
        // never writes that (the entries are the members of an object), so the text is edited as the merge
        // would leave it.
        asset_meta meta = {};
        meta.id = test_id(70);
        meta.importerId = std::string(test_importer::ID);
        meta.importerVersion = 1;
        meta.subAssets = {sub_asset_entry{"Body", test_id(71)}};
        fixture.write_source("robot.ta", "sub Body\nrobot");
        CONJURE_REQUIRE_OK(write_asset_meta(*fixture.fileSystem, "assets/robot.ta.meta", meta));
        std::string text = fixture.fileSystem->read_text_file("assets/robot.ta.meta").value();
        const std::string entry = "\"Body\": \"" + test_id(71).to_string() + "\"";
        const usize at = text.find(entry);
        REQUIRE(at != std::string::npos);
        text.insert(at, entry + ", ");
        CONJURE_REQUIRE_OK(fixture.fileSystem->write_file("assets/robot.ta.meta", bytes_of(text)));
        REQUIRE(read_asset_meta(*fixture.fileSystem, "assets/robot.ta.meta").value().subAssets.size() == 2);

        std::optional<import_report> report = std::nullopt;
        SUBCASE("found by a scan") {
            core::result<scan_report> scanned = fixture.database->scan();
            CONJURE_REQUIRE_OK(scanned);
            CHECK(scanned.value().duplicateUuids == 0);
            core::result<import_report> imported = fixture.database->import_stale(fixture.jobs);
            CONJURE_REQUIRE_OK(imported);
            report = std::move(imported).value();
        }
        SUBCASE("added while the editor runs") {
            core::result<asset_id> added = fixture.database->add_file("assets://robot.ta");
            CONJURE_REQUIRE_OK(added);
            core::result<import_report> imported =
              fixture.database->import(std::vector<asset_id>{added.value()}, fixture.jobs);
            CONJURE_REQUIRE_OK(imported);
            report = std::move(imported).value();
        }
        REQUIRE(report.has_value());
        REQUIRE(report->sourcesImported == 1);
        CHECK(report->sourcesFailed == 0);
        CHECK(fixture.database->status_of(test_id(70)) == std::optional(asset_record_status::OK));
        CHECK(fixture.database->find_by_path("assets://robot.ta#Body") == std::optional<asset_id>(test_id(71)));
        CHECK(fixture.database->record_count() == 2);
        CHECK(text_of(fixture.cache().read(test_id(71)).value().payload) == "Body:robot");
        CHECK(logs.count(core::log_level::WARN) == 0);

        // And at the starts after it.
        core::result<scan_report> rescanned = fixture.database->scan();
        CONJURE_REQUIRE_OK(rescanned);
        CHECK(rescanned.value().duplicateUuids == 0);
        CHECK(fixture.database->stale_ids().empty());
        CHECK(fixture.database->record_count() == 2);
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

    TEST_CASE("regression - A9-5 a first cached file that cannot be written leaves the source stale without a scan") {
        using operation = probe_file_system::operation;
        pipeline_fixture fixture(PROBED_DATABASE);
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        const rewritten_robot robot = import_then_rewrite_robot(fixture);

        // The very first write fails, so not one cached file is replaced: only the record can say that the
        // cache still holds the older version. Hot reload imports a saved file like this, with no scan.
        SUBCASE("the write is refused") {
            fixture.probe.fail_call(operation::WRITE_FILE, ".cab.tmp", 1);
        }
        SUBCASE("the disk fills up during the write") {
            fixture.probe.fail_write_halfway(".cab.tmp", 1);
        }
        core::result<import_report> report =
          fixture.database->import(std::vector<asset_id>{robot.robot}, fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().sourcesFailed == 1);
        CHECK(blob_bytes(fixture, robot.robot) == robot.robotBlob);
        CHECK(blob_bytes(fixture, robot.body) == robot.bodyBlob);
        CHECK(blob_bytes(fixture, robot.head) == robot.headBlob);
        CHECK(temporaries_in_cache(fixture) == 0);
        CHECK(fixture.database->stale_ids() == std::vector<asset_id>{robot.robot});

        fixture.probe.clear_failures();
        report = fixture.database->import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().sourcesImported == 1);
        check_robot_is_whole_at(fixture, robot, "v2");
        CHECK(fixture.database->stale_ids().empty());
    }

    TEST_CASE("regression - A9-5 a settings change that could not be written to the cache stays stale without a scan") {
        using operation = probe_file_system::operation;
        pipeline_fixture fixture(PROBED_DATABASE);
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        fixture.write_source("a.ta", "lower");
        fixture.scan_and_import();
        const asset_id id = fixture.id_of("a.ta");

        // Only the settings change, in the .meta on disk (a text editor, a version control update), and the
        // source is imported at once. The source's bytes are the ones the cached file was made from.
        asset_meta meta = fixture.database->read_meta(id).value();
        meta.settings = core::json::object({{"upper", true}});
        CONJURE_REQUIRE_OK(write_asset_meta(*fixture.fileSystem, "assets/a.ta.meta", meta));
        fixture.probe.fail_call(operation::WRITE_FILE, ".cab.tmp", 1);
        core::result<import_report> report = fixture.database->import(std::vector<asset_id>{id}, fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().sourcesFailed == 1);
        CHECK(text_of(fixture.cache().read(id).value().payload) == "lower");
        CHECK(fixture.database->stale_ids() == std::vector<asset_id>{id});

        fixture.probe.clear_failures();
        report = fixture.database->import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().sourcesImported == 1);
        CHECK(text_of(fixture.cache().read(id).value().payload) == "LOWER");
        CHECK(fixture.database->stale_ids().empty());
    }

    TEST_CASE("regression - A9-5 a first rename that fails replaces nothing and leaves the meta as it was") {
        using operation = probe_file_system::operation;
        pipeline_fixture fixture(PROBED_DATABASE);
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        const rewritten_robot robot = import_then_rewrite_robot(fixture);
        // The new version has one more sub-asset, whose uuid only this import knows.
        fixture.write_source("robot.ta", "sub Body\nsub Head\nsub Arm\nv2");
        const std::string metaBefore = fixture.fileSystem->read_text_file("assets/robot.ta.meta").value();

        // Every file is staged, and the first one cannot be put in place.
        fixture.probe.fail_call(operation::RENAME, ".cab", 1);
        core::result<import_report> report =
          fixture.database->import(std::vector<asset_id>{robot.robot}, fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().sourcesFailed == 1);
        REQUIRE(report.value().failures.size() == 1);
        CHECK(report.value().failures[0].message.find("nothing was replaced") != std::string::npos);
        CHECK(blob_bytes(fixture, robot.robot) == robot.robotBlob);
        CHECK(blob_bytes(fixture, robot.body) == robot.bodyBlob);
        CHECK(blob_bytes(fixture, robot.head) == robot.headBlob);
        CHECK(temporaries_in_cache(fixture) == 0);
        CHECK(fixture.database->stale_ids() == std::vector<asset_id>{robot.robot});

        // No cached file exists under the new sub-asset's uuid, so the meta has no reason to keep it.
        CHECK(fixture.fileSystem->read_text_file("assets/robot.ta.meta").value() == metaBefore);
        CHECK_FALSE(fixture.database->find_by_path("assets://robot.ta#Arm").has_value());

        fixture.probe.clear_failures();
        report = fixture.database->import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().sourcesImported == 1);
        check_robot_is_whole_at(fixture, robot, "v2");
        const std::optional<asset_id> arm = fixture.database->find_by_path("assets://robot.ta#Arm");
        REQUIRE(arm.has_value());
        CHECK(text_of(fixture.cache().read(*arm).value().payload) == "Arm:v2");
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

    TEST_CASE("regression - A9-4 a refused source moved outside the editor is still owed its import") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        const imported_robot original = import_robot(fixture);
        const std::string source = fixture.fileSystem->read_text_file("assets/robot.ta").value();
        const std::string meta = fixture.fileSystem->read_text_file("assets/robot.ta.meta").value();
        const asset_id copy = copy_takes_body_while_robot_is_away(fixture, original);

        // The original is back and is told that the copy has the uuid: IMPORT_FAILED, and not stale.
        fixture.write_source("robot.ta", source);
        CONJURE_REQUIRE_OK(fixture.fileSystem->write_file("assets/robot.ta.meta", bytes_of(meta)));
        fixture.scan_and_import();
        REQUIRE(fixture.database->status_of(original.robot) == std::optional(asset_record_status::IMPORT_FAILED));
        REQUIRE_FALSE(fixture.database->is_stale(original.robot));

        // The user deletes the copy in the editor, so nothing is in the model's way any more. The model still
        // shows its failed import, and only a scan would ask for the import that repairs it.
        CONJURE_REQUIRE_OK(fixture.database->delete_asset(copy));
        REQUIRE_FALSE(fixture.database->find(original.body).has_value());
        REQUIRE(fixture.database->status_of(original.robot) == std::optional(asset_record_status::IMPORT_FAILED));

        // Then the user renames the model with its meta in a file manager. Hot reload marks the old name missing
        // when the watcher reports it gone, and adds the new name; the two can come either way.
        move_outside_editor(*fixture.fileSystem, "assets/robot.ta", "assets/robot_mk1.ta");
        SUBCASE("the old name is reported gone first") {
            CONJURE_REQUIRE_OK(fixture.database->mark_source_missing(original.robot));
        }
        SUBCASE("the new name is reported first") {}
        const core::result<asset_id> added = fixture.database->add_file("assets://robot_mk1.ta");
        CONJURE_REQUIRE_OK(added);
        REQUIRE(added.value() == original.robot);

        // A move repairs nothing: the model does not read as in order without its mesh. The import that failed
        // is owed at the new place, and there it brings the mesh back, under the uuid that scenes refer to.
        CHECK(fixture.database->is_stale(original.robot));
        core::result<import_report> report = fixture.database->import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().sourcesImported == 1);
        CHECK(report.value().sourcesFailed == 0);
        CHECK(fixture.database->status_of(original.robot) == std::optional(asset_record_status::OK));
        const std::optional<asset_record> body = fixture.database->find(original.body);
        REQUIRE(body.has_value());
        CHECK(body->parentId == original.robot);
        CHECK(body->relativePath == "robot_mk1.ta");
        CHECK(body->status == asset_record_status::OK);
        CHECK(blob_bytes(fixture, original.body) == original.bodyBlob);
    }

    TEST_CASE("regression - A9-4 a source that arrives under a new name is told who took its sub-asset meanwhile") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        const imported_robot original = import_robot(fixture);
        const std::string source = fixture.fileSystem->read_text_file("assets/robot.ta").value();
        const std::string meta = fixture.fileSystem->read_text_file("assets/robot.ta.meta").value();

        // The original is away for one start (another branch) while a copy whose meta lists the uuid of the
        // original's Body is in the project: nothing has that uuid then, so the copy takes it. The record of the
        // original waits as missing, and nothing on it says that its Body went to another asset.
        const asset_id copy = copy_takes_body_while_robot_is_away(fixture, original);
        REQUIRE(fixture.database->status_of(original.robot) == std::optional(asset_record_status::MISSING_SOURCE));

        // The original comes back in another folder, with its meta. Its own cached file is still good, so only
        // the move can ask for the import that says who has the uuid of its Body now.
        CONJURE_REQUIRE_OK(fixture.fileSystem->write_file("assets/parts/robot.ta", bytes_of(source)));
        CONJURE_REQUIRE_OK(fixture.fileSystem->write_file("assets/parts/robot.ta.meta", bytes_of(meta)));
        const core::result<asset_id> added = fixture.database->add_file("assets://parts/robot.ta");
        CONJURE_REQUIRE_OK(added);
        REQUIRE(added.value() == original.robot);
        CHECK(fixture.database->is_stale(original.robot));
        core::result<import_report> report = fixture.database->import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().sourcesImported == 0);
        REQUIRE(report.value().failures.size() == 1);
        CHECK(report.value().failures[0].id == original.robot);
        CHECK(report.value().failures[0].message.find("assets://robot2.ta#Body") != std::string::npos);
        CHECK(fixture.database->status_of(original.robot) == std::optional(asset_record_status::IMPORT_FAILED));

        // The copy keeps what it took, and nothing asks for the refused import again until something changes.
        REQUIRE(fixture.database->find(original.body).has_value());
        CHECK(fixture.database->find(original.body)->parentId == copy);
        CHECK_FALSE(fixture.database->is_stale(original.robot));
    }
}
