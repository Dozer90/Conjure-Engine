#include "conjure/testing/doctest.h"
#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/assert_capture.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"
#include "assets_test_support.h"

#include "conjure/assets/asset_database.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/memory_file_system.h"
#include "conjure/core/vfs/native_file_system.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <format>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::assets;
using namespace conjure::assets::testing;

namespace {
    /// <summary>
    /// A committed meta of the read-only mount's cases: a fixed uuid and test_importer.
    /// </summary>
    void write_committed_meta(core::vfs::file_system &fileSystem, std::string_view sourcePath, u64 index) {
        asset_meta meta = {};
        meta.id = test_id(index);
        meta.importerId = std::string(test_importer::ID);
        meta.importerVersion = 1;
        CONJURE_REQUIRE_OK(write_asset_meta(fileSystem, meta_path_of(sourcePath), meta));
    }

    /// <summary>
    /// Every file of a file system with its bytes, sorted by path: equal before and after means nothing was written.
    /// </summary>
    [[nodiscard]] std::vector<std::pair<std::string, std::string>> file_contents(core::vfs::file_system &fileSystem) {
        std::vector<std::pair<std::string, std::string>> files = {};
        CONJURE_REQUIRE_OK(fileSystem.enumerate(
          "",
          core::vfs::enumerate_flags::RECURSIVE | core::vfs::enumerate_flags::FILES,
          [&](std::string_view path, const core::vfs::file_stat &) {
              files.emplace_back(std::string(path), std::string());
          }
        ));
        for (auto &[path, text] : files) {
            core::result<std::vector<std::byte>> bytes = fileSystem.read_file(path);
            CONJURE_REQUIRE_OK(bytes);
            text = text_of(bytes.value());
        }
        std::sort(files.begin(), files.end());
        return files;
    }

    /// <summary>
    /// Moves the sources of a deletion to "kept/<uuid>" and back, all but 'leaves', and answers an error for 'refuses'.
    /// </summary>
    class moving_keeper final : public deleted_source_keeper {
        public:
            asset_id leaves = {};
            asset_id refuses = {};
            std::vector<asset_id> taken = {};
            std::vector<asset_id> returned = {};

        public:
            [[nodiscard]] core::result<bool> keep(
              const asset_id &id,
              core::vfs::file_system &files,
              std::string_view path
            ) override {
                if (id == refuses) {
                    return core::error(core::error_code::IO_FAILURE, "the disk is full");
                }
                if (id == leaves) {
                    return false;
                }
                CONJURE_TRY(files.create_directories("kept"));
                CONJURE_TRY(files.rename(path, "kept/" + id.to_string()));
                taken.push_back(id);
                return true;
            }

            [[nodiscard]] core::result<void> give_back(
              const asset_id &id,
              core::vfs::file_system &files,
              std::string_view path
            ) override {
                CONJURE_TRY(files.rename("kept/" + id.to_string(), path));
                returned.push_back(id);
                return core::result<void>::success();
            }
    };

    /// <summary>
    /// test_importer under another id that claims no extension and upper-cases by default: it reads the same
    /// sources but only gets one whose .meta names it, like the collision-mesh importer and a .glb.
    /// </summary>
    class shout_importer final : public asset_importer {
        public:
            static constexpr std::string_view ID = "conjure.test.shout";

        private:
            test_importer mInner = {};

        public:
            [[nodiscard]] std::string_view id() const noexcept override {
                return ID;
            }
            [[nodiscard]] u32 version() const noexcept override {
                return 3;
            }
            [[nodiscard]] std::span<const std::string_view> extensions() const noexcept override {
                return {};
            }
            [[nodiscard]] core::json::document default_settings() const override {
                return core::json::object({{"upper", true}});
            }
            [[nodiscard]] core::json::document describe_settings() const override {
                return core::json::array({
                  core::json::object({{"key", "upper"}, {"label", "Upper case"}, {"kind", "switch"}})
                });
            }
            [[nodiscard]] core::result<import_output> import(import_context &context) const override {
                return mInner.import(context);
            }
    };

    /// <summary>
    /// test_importer under another id, with its version and its default settings. The cached files of the two
    /// cannot be told apart, so only the record knows that a source was switched from one to the other.
    /// </summary>
    class twin_importer final : public asset_importer {
        public:
            static constexpr std::string_view ID = "conjure.test.twin";

        private:
            test_importer mInner = {};

        public:
            [[nodiscard]] std::string_view id() const noexcept override {
                return ID;
            }
            [[nodiscard]] u32 version() const noexcept override {
                return mInner.version();
            }
            [[nodiscard]] std::span<const std::string_view> extensions() const noexcept override {
                return {};
            }
            [[nodiscard]] core::json::document default_settings() const override {
                return mInner.default_settings();
            }
            [[nodiscard]] core::result<import_output> import(import_context &context) const override {
                return mInner.import(context);
            }
    };
}

TEST_SUITE("assets/asset_database") {

    TEST_CASE("split_asset_path and make_asset_path - round trip and reject malformed paths") {
        const std::optional<asset_path_parts> full = split_asset_path("assets://models/robot.gltf#mesh/Body");
        REQUIRE(full.has_value());
        CHECK(full->mount == "assets");
        CHECK(full->relativePath == "models/robot.gltf");
        CHECK(full->subPath == "mesh/Body");
        CHECK(
          make_asset_path(full->mount, full->relativePath, full->subPath) == "assets://models/robot.gltf#mesh/Body"
        );

        const std::optional<asset_path_parts> primary = split_asset_path("engine://a.ta");
        REQUIRE(primary.has_value());
        CHECK(primary->subPath.empty());
        CHECK(make_asset_path("engine", "a.ta") == "engine://a.ta");
        CHECK_FALSE(split_asset_path("no-scheme").has_value());
        CHECK_FALSE(split_asset_path("://x").has_value());
        CHECK_FALSE(split_asset_path("assets://").has_value());
        CHECK(to_string(asset_record_status::NO_IMPORTER) == "NO_IMPORTER");
    }

    TEST_CASE("asset_database - mounts are validated and scan needs open") {
        pipeline_fixture fixture = {};
        CONJURE_CHECK_ERROR(fixture.database->add_mount("assets", "elsewhere"), core::error_code::ALREADY_EXISTS);
        CONJURE_CHECK_ERROR(fixture.database->add_mount("", "x"), core::error_code::INVALID_ARGUMENT);
        CONJURE_CHECK_ERROR(fixture.database->add_mount("bad://", "x"), core::error_code::INVALID_ARGUMENT);
        CHECK(fixture.database->mounts().size() == 2);
        CHECK(fixture.database->is_open());
        CHECK(fixture.database->platform() == "test");

        asset_type_registry types = {};
        importer_registry importers = {};
        asset_database closed(*fixture.fileSystem, importers, types);
        CONJURE_CHECK_ERROR(closed.scan(), core::error_code::INVALID_STATE);
        CONJURE_CHECK_ERROR(closed.import_stale(fixture.jobs), core::error_code::INVALID_STATE);
        CONJURE_CHECK_ERROR(closed.add_file("assets://x.ta"), core::error_code::INVALID_STATE);
        CONJURE_CHECK_ERROR(closed.save_snapshot(), core::error_code::INVALID_STATE);
        CONJURE_CHECK_ERROR(closed.open("cache", ""), core::error_code::INVALID_ARGUMENT);
        CHECK_FALSE(closed.is_open());
    }

    TEST_CASE("asset_database - scan creates metas and uuids and a rescan is stable") {
        pipeline_fixture fixture = {};
        fixture.write_source("a.ta", "A");
        fixture.write_source("dir/b.ta", "B");
        fixture.write_source("notes.xyz", "no importer");

        core::result<scan_report> first = fixture.database->scan();
        CONJURE_REQUIRE_OK(first);
        CHECK(first.value().filesScanned == 3);
        CHECK(first.value().metasCreated == 3);
        CHECK(first.value().recordsAdded == 3);
        CHECK(first.value().missingImporters == 1);
        CHECK(first.value().stale.size() == 2);
        CHECK(fixture.fileSystem->exists("assets/a.ta.meta"));
        CHECK(fixture.fileSystem->exists("assets/dir/b.ta.meta"));
        CHECK(fixture.fileSystem->exists("assets/notes.xyz.meta"));

        core::result<asset_meta> meta = read_asset_meta(*fixture.fileSystem, "assets/a.ta.meta");
        CONJURE_REQUIRE_OK(meta);
        CHECK(meta.value().importerId == "conjure.test.text");
        CHECK(meta.value().importerVersion == 1);
        CHECK(meta.value().settings.root()["upper"].is_bool());
        const asset_id idA = fixture.id_of("a.ta");
        CHECK(meta.value().id == idA);

        const std::optional<asset_record> record = fixture.database->find(idA);
        REQUIRE(record.has_value());
        CHECK(record->relativePath == "a.ta");
        CHECK(record->mountIndex == 0);
        CHECK(record->status == asset_record_status::OK);
        CHECK(record->importerId == "conjure.test.text");
        CHECK(record->sourceSize == 1);
        CHECK(record->sourceHash != 0);
        CHECK(record->displayName == "a");
        CHECK(record->type == asset_type_id::INVALID);
        CHECK(fixture.database->find(fixture.id_of("notes.xyz"))->status == asset_record_status::NO_IMPORTER);

        core::result<scan_report> second = fixture.database->scan();
        CONJURE_REQUIRE_OK(second);
        CHECK(second.value().metasCreated == 0);
        CHECK(second.value().recordsAdded == 0);
        CHECK(second.value().hashed == 0);
        CHECK(fixture.id_of("a.ta") == idA);
        CHECK(fixture.database->record_count() == 3);
    }

    TEST_CASE("asset_database - path, file path and sub path lookups") {
        pipeline_fixture fixture = {};
        fixture.write_source("robot.ta", "sub Body\nsub Head\nrobot");
        fixture.scan_and_import();
        const asset_id robot = fixture.id_of("robot.ta");
        const std::optional<asset_id> body = fixture.database->find_by_path("assets://robot.ta#Body");
        REQUIRE(body.has_value());
        CHECK(*body != robot);
        const std::optional<asset_record> bodyRecord = fixture.database->find(*body);
        REQUIRE(bodyRecord.has_value());
        CHECK(bodyRecord->is_sub_asset());
        CHECK(bodyRecord->parentId == robot);
        CHECK(bodyRecord->subPath == "Body");
        CHECK(bodyRecord->type == asset_type_traits<test_asset>::id());
        CHECK(bodyRecord->displayName == "Body");
        CHECK(fixture.database->asset_path_of(*body) == "assets://robot.ta#Body");
        CHECK(fixture.database->asset_path_of(robot) == "assets://robot.ta");
        CHECK(fixture.database->file_path_of(*body) == "assets/robot.ta");
        CHECK(fixture.database->find_by_file_path("assets/robot.ta") == robot);
        CHECK_FALSE(fixture.database->find_by_file_path("assets/other.ta").has_value());
        CHECK_FALSE(fixture.database->find_by_path("assets://robot.ta#Nope").has_value());
        CHECK_FALSE(fixture.database->asset_path_of(test_id(99)).has_value());

        // Sub-asset uuids are persisted in the meta and stable across a rescan and re-import.
        core::result<asset_meta> meta = fixture.database->read_meta(*body);
        CONJURE_REQUIRE_OK(meta);
        REQUIRE(meta.value().find_sub_asset("Body") != nullptr);
        CHECK(meta.value().find_sub_asset("Body")->id == *body);
        fixture.write_source("robot.ta", "sub Body\nsub Head\nrobot v2");
        fixture.scan_and_import();
        CHECK(fixture.database->find_by_path("assets://robot.ta#Body") == body);
        CHECK(fixture.database->record_count() == 3);
    }

    TEST_CASE("asset_database - duplicate uuid policy keeps the asset that had the uuid, whichever sorts first") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        fixture.write_source("b.ta", "B");
        fixture.scan_and_import();
        const asset_id id = fixture.id_of("b.ta");
        core::result<std::string> meta = fixture.fileSystem->read_text_file("assets/b.ta.meta");
        CONJURE_REQUIRE_OK(meta);
        fixture.write_source("a.ta", "A");
        CONJURE_REQUIRE_OK(fixture.fileSystem->write_file("assets/a.ta.meta", bytes_of(meta.value())));

        core::result<scan_report> report = fixture.database->scan();
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().duplicateUuids == 1);
        CHECK(fixture.id_of("b.ta") == id);
        const std::optional<asset_id> second = fixture.database->find_by_path("assets://a.ta");
        REQUIRE(second.has_value());
        CHECK(*second != id);
        CHECK(fixture.database->find(*second)->status == asset_record_status::DUPLICATE_UUID);
        CHECK(fixture.database->find(id)->relativePath == "b.ta");
        CHECK(logs.contains(core::log_level::WARN, "already owned"));

        // The duplicate is never rewritten and its transient id is stable across rescans.
        CHECK(fixture.fileSystem->read_text_file("assets/a.ta.meta").value() == meta.value());
        CONJURE_REQUIRE_OK(fixture.database->scan());
        CHECK(fixture.database->find_by_path("assets://a.ta") == second);
        core::result<import_report> imported = fixture.database->import(std::vector<asset_id>{*second}, fixture.jobs);
        CONJURE_REQUIRE_OK(imported);
        CHECK(imported.value().sourcesSkipped == 1);
        CHECK(imported.value().sourcesImported == 0);

        // What refers to the uuid still gets the original's content, also once everything stale is imported.
        CONJURE_REQUIRE_OK(fixture.database->import_stale(fixture.jobs));
        asset_handle original = fixture.manager->load(id);
        fixture.manager->flush();
        REQUIRE(original.state() == asset_state::LOADED);
        CHECK(original.get<test_asset>()->content == "B");
    }

    TEST_CASE("regression - a model copied with its meta leaves the original its uuid and its sub-asset") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        fixture.write_source("robot.ta", "sub Body\nrobot");
        fixture.scan_and_import();
        const asset_id robot = fixture.id_of("robot.ta");
        const asset_id body = fixture.database->find_by_path("assets://robot.ta#Body").value();
        const std::string meta = fixture.fileSystem->read_text_file("assets/robot.ta.meta").value();

        // A file manager copies the model together with its meta. The copy's name is shorter and sorts first,
        // so whatever the order, the copy is asked before the original.
        fixture.write_source("bot.ta", "sub Body\nrobot");
        CONJURE_REQUIRE_OK(fixture.fileSystem->write_file("assets/bot.ta.meta", bytes_of(meta)));

        std::unique_ptr<asset_database> restarted = nullptr;
        asset_database *database = fixture.database.get();
        SUBCASE("found by a scan while the editor runs") {}
        SUBCASE("found at the next start") {
            restarted = std::make_unique<asset_database>(
              *fixture.fileSystem,
              fixture.importers,
              fixture.manager->types(),
              &fixture.jobs
            );
            CONJURE_REQUIRE_OK(restarted->add_mount("assets", "assets"));
            CONJURE_REQUIRE_OK(restarted->add_mount("engine", "engine"));
            CONJURE_REQUIRE_OK(restarted->open(".conjure/cache", "test"));
            database = restarted.get();
        }

        core::result<scan_report> report = database->scan();
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().duplicateUuids == 1);
        CHECK(database->find_by_path("assets://robot.ta") == std::optional<asset_id>(robot));
        CHECK(database->find_by_path("assets://robot.ta#Body") == std::optional<asset_id>(body));
        CHECK(database->status_of(robot) == std::optional(asset_record_status::OK));
        CHECK(database->status_of(body) == std::optional(asset_record_status::OK));
        const std::optional<asset_id> copy = database->find_by_path("assets://bot.ta");
        REQUIRE(copy.has_value());
        CHECK(database->status_of(*copy) == std::optional(asset_record_status::DUPLICATE_UUID));
        CHECK_FALSE(database->find_by_path("assets://bot.ta#Body").has_value());
        CHECK(logs.contains(core::log_level::WARN, "assets://bot.ta declares uuid"));
        CHECK(logs.contains(core::log_level::WARN, "already owned by assets://robot.ta; excluded"));
        CHECK(database->stale_ids().empty());   // the original's cached files are as good as before

        // The same at every later scan, and the copy's meta is never rewritten.
        CONJURE_REQUIRE_OK(database->scan());
        CHECK(database->find_by_path("assets://robot.ta") == std::optional<asset_id>(robot));
        CHECK(database->find_by_path("assets://bot.ta") == copy);
        CHECK(fixture.fileSystem->read_text_file("assets/bot.ta.meta").value() == meta);

        // Deleting the original afterwards makes the copy the asset: a copy and a delete are a move.
        CONJURE_REQUIRE_OK(fixture.fileSystem->remove("assets/robot.ta"));
        CONJURE_REQUIRE_OK(fixture.fileSystem->remove("assets/robot.ta.meta"));
        CONJURE_REQUIRE_OK(database->scan());
        CHECK(database->find_by_path("assets://bot.ta") == std::optional<asset_id>(robot));
        CHECK(database->find_by_path("assets://bot.ta#Body") == std::optional<asset_id>(body));
        CHECK_FALSE(database->find_by_path("assets://robot.ta").has_value());
    }

    TEST_CASE("regression - a copy does not take the uuid of an original whose meta cannot be read for one start") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        fixture.write_source("robot.ta", "robot");
        fixture.scan_and_import();
        const asset_id robot = fixture.id_of("robot.ta");
        const std::string meta = fixture.fileSystem->read_text_file("assets/robot.ta.meta").value();
        fixture.write_source("bot.ta", "robot");
        CONJURE_REQUIRE_OK(fixture.fileSystem->write_file("assets/bot.ta.meta", bytes_of(meta)));
        CONJURE_REQUIRE_OK(fixture.database->scan());
        REQUIRE(fixture.database->find_by_path("assets://robot.ta") == std::optional<asset_id>(robot));

        // A merge leaves its conflict markers in the original's meta, and they stay for two scans.
        const std::string conflicted = "<<<<<<< ours\n" + meta + "=======\n" + meta + ">>>>>>> theirs\n";
        CONJURE_REQUIRE_OK(fixture.fileSystem->write_file("assets/robot.ta.meta", bytes_of(conflicted)));
        for (u32 start = 0; start < 2; ++start) {
            CAPTURE(start);
            CONJURE_REQUIRE_OK(fixture.database->scan());
            const std::optional<asset_id> original = fixture.database->find_by_path("assets://robot.ta");
            REQUIRE(original.has_value());
            CHECK(fixture.database->status_of(*original) == std::optional(asset_record_status::META_INVALID));
            const std::optional<asset_id> copy = fixture.database->find_by_path("assets://bot.ta");
            REQUIRE(copy.has_value());
            CHECK(*copy != robot);
            CHECK(fixture.database->status_of(*copy) == std::optional(asset_record_status::DUPLICATE_UUID));
        }

        // The meta is repaired: the original is the asset again, and the copy is still the copy.
        CONJURE_REQUIRE_OK(fixture.fileSystem->write_file("assets/robot.ta.meta", bytes_of(meta)));
        CONJURE_REQUIRE_OK(fixture.database->scan());
        CHECK(fixture.database->find_by_path("assets://robot.ta") == std::optional<asset_id>(robot));
        CHECK(fixture.database->status_of(robot) == std::optional(asset_record_status::OK));
        const std::optional<asset_id> copy = fixture.database->find_by_path("assets://bot.ta");
        REQUIRE(copy.has_value());
        CHECK(fixture.database->status_of(*copy) == std::optional(asset_record_status::DUPLICATE_UUID));
    }

    TEST_CASE("regression - a copy made while the original's meta cannot be read takes none of its uuids") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        fixture.write_source("robot.ta", "sub Body\nrobot");
        fixture.scan_and_import();
        const asset_id robot = fixture.id_of("robot.ta");
        const asset_id body = fixture.id_of("robot.ta#Body");
        const std::string meta = fixture.fileSystem->read_text_file("assets/robot.ta.meta").value();
        const std::string conflicted = "<<<<<<< ours\n" + meta + "=======\n" + meta + ">>>>>>> theirs\n";
        const auto put_copy = [&fixture, &meta] {
            fixture.write_source("bot.ta", "sub Body\nrobot");
            CONJURE_REQUIRE_OK(fixture.fileSystem->write_file("assets/bot.ta.meta", bytes_of(meta)));
        };
        // What refers to the model or to its Body must not resolve to the copy: the asset's records wait where
        // they were, and the copy has no record under either uuid.
        const auto check_kept = [&fixture, &robot, &body] {
            const std::optional<asset_record> kept = fixture.database->find(robot);
            REQUIRE(kept.has_value());
            CHECK(kept->relativePath == "robot.ta");
            CHECK(kept->status == asset_record_status::MISSING_SOURCE);
            CHECK(fixture.database->find_by_path("assets://robot.ta#Body") == std::optional<asset_id>(body));
            CHECK_FALSE(fixture.database->find_by_path("assets://bot.ta#Body").has_value());
            const std::optional<asset_id> copy = fixture.database->find_by_path("assets://bot.ta");
            CHECK((!copy.has_value() || *copy != robot));
        };

        SUBCASE("the copy is there at the next two starts") {
            // A merge leaves its conflict markers in the meta, and someone puts the last good version of the
            // model and its meta beside it, under a shorter name that a scan asks first.
            CONJURE_REQUIRE_OK(fixture.fileSystem->write_file("assets/robot.ta.meta", bytes_of(conflicted)));
            put_copy();
            for (u32 start = 0; start < 2; ++start) {
                CAPTURE(start);
                CONJURE_REQUIRE_OK(fixture.database->scan());
                check_kept();
                const std::optional<asset_id> copy = fixture.database->find_by_path("assets://bot.ta");
                REQUIRE(copy.has_value());
                CHECK(fixture.database->status_of(*copy) == std::optional(asset_record_status::DUPLICATE_UUID));
            }
        }
        SUBCASE("the copy arrives after the meta was repaired and before the next scan") {
            // Only a scan takes the asset's records up again, so they still wait as missing.
            CONJURE_REQUIRE_OK(fixture.fileSystem->write_file("assets/robot.ta.meta", bytes_of(conflicted)));
            CONJURE_REQUIRE_OK(fixture.database->scan());
            CONJURE_REQUIRE_OK(fixture.fileSystem->write_file("assets/robot.ta.meta", bytes_of(meta)));
            put_copy();
            const core::result<asset_id> added = fixture.database->add_file("assets://bot.ta");
            CONJURE_CHECK_ERROR(added, assets_error::DUPLICATE_UUID);
            check_kept();
        }
        SUBCASE("the copy arrives while the editor is open") {
            // The editor was started with the conflict in the meta, so the asset's records wait as missing
            // although its source is there. The copy that appears then is not that asset, moved.
            CONJURE_REQUIRE_OK(fixture.fileSystem->write_file("assets/robot.ta.meta", bytes_of(conflicted)));
            CONJURE_REQUIRE_OK(fixture.database->scan());
            put_copy();
            const core::result<asset_id> added = fixture.database->add_file("assets://bot.ta");
            CONJURE_CHECK_ERROR(added, assets_error::DUPLICATE_UUID);
            check_kept();
        }

        // The meta is repaired: the original is the asset again, with its Body, and the copy is the copy.
        CONJURE_REQUIRE_OK(fixture.fileSystem->write_file("assets/robot.ta.meta", bytes_of(meta)));
        CONJURE_REQUIRE_OK(fixture.database->scan());
        CHECK(fixture.database->find_by_path("assets://robot.ta") == std::optional<asset_id>(robot));
        CHECK(fixture.database->status_of(robot) == std::optional(asset_record_status::OK));
        CHECK(fixture.database->find_by_path("assets://robot.ta#Body") == std::optional<asset_id>(body));
        const std::optional<asset_id> copy = fixture.database->find_by_path("assets://bot.ta");
        REQUIRE(copy.has_value());
        CHECK(fixture.database->status_of(*copy) == std::optional(asset_record_status::DUPLICATE_UUID));
    }

    TEST_CASE("regression - add_file still follows an asset whose record waits as missing and whose file is gone") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        fixture.write_source("robot.ta", "sub Body\nrobot");
        fixture.scan_and_import();
        const asset_id robot = fixture.id_of("robot.ta");
        const asset_id body = fixture.id_of("robot.ta#Body");
        const std::string meta = fixture.fileSystem->read_text_file("assets/robot.ta.meta").value();

        // The conflict is settled by moving the model away, with the good meta: nothing is left at the old path
        // but the unreadable meta, or a file that is a new asset by its own meta.
        CONJURE_REQUIRE_OK(fixture.fileSystem->write_file("assets/robot.ta.meta", bytes_of("<<<<<<< ours\n")));
        CONJURE_REQUIRE_OK(fixture.database->scan());
        REQUIRE(fixture.database->status_of(robot) == std::optional(asset_record_status::MISSING_SOURCE));
        fixture.write_source("kept/robot.ta", "sub Body\nrobot");
        CONJURE_REQUIRE_OK(fixture.fileSystem->write_file("assets/kept/robot.ta.meta", bytes_of(meta)));
        SUBCASE("the source at the old path is gone") {
            CONJURE_REQUIRE_OK(fixture.fileSystem->remove("assets/robot.ta"));
        }
        SUBCASE("the file at the old path has a meta of its own now") {
            asset_meta other = {};
            other.id = test_id(77);
            other.importerId = std::string(test_importer::ID);
            other.importerVersion = 1;
            CONJURE_REQUIRE_OK(write_asset_meta(*fixture.fileSystem, "assets/robot.ta.meta", other));
        }
        const core::result<asset_id> added = fixture.database->add_file("assets://kept/robot.ta");
        CONJURE_REQUIRE_OK(added);
        CHECK(added.value() == robot);
        CHECK(fixture.database->find_by_path("assets://kept/robot.ta#Body") == std::optional<asset_id>(body));
    }

    TEST_CASE("regression - a meta whose top uuid is another asset's sub-asset leaves that asset its sub-asset") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        fixture.write_source("robot.ta", "sub Body\nrobot");
        fixture.scan_and_import();
        const asset_id body = fixture.id_of("robot.ta#Body");

        // A meta written by hand or by a script gives a new source the uuid of robot's Body, and its shorter
        // name is asked first.
        asset_meta taken = {};
        taken.id = body;
        taken.importerId = std::string(test_importer::ID);
        taken.importerVersion = 1;
        fixture.write_source("bot.ta", "bot");
        CONJURE_REQUIRE_OK(write_asset_meta(*fixture.fileSystem, "assets/bot.ta.meta", taken));
        CONJURE_REQUIRE_OK(fixture.database->scan());
        CHECK(fixture.database->find_by_path("assets://robot.ta#Body") == std::optional<asset_id>(body));
        const std::optional<asset_id> other = fixture.database->find_by_path("assets://bot.ta");
        REQUIRE(other.has_value());
        CHECK(fixture.database->status_of(*other) == std::optional(asset_record_status::DUPLICATE_UUID));
        CHECK(logs.contains(core::log_level::WARN, "already owned by assets://robot.ta#Body; excluded"));
        CHECK(fixture.database->stale_ids().empty());
    }

    TEST_CASE("asset_database - a read-only mount's asset takes its uuid from a project asset that had it") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        core::vfs::memory_file_system content = {};
        asset_database database(*fixture.fileSystem, fixture.importers, fixture.manager->types(), &fixture.jobs);
        CONJURE_REQUIRE_OK(database.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(database.add_mount("engine", "", content, true));
        CONJURE_REQUIRE_OK(database.open(".conjure/cache", "test"));
        fixture.write_source("prop.ta", "project prop");
        write_committed_meta(*fixture.fileSystem, "assets/prop.ta", 1);
        CONJURE_REQUIRE_OK(database.scan());
        REQUIRE(database.find_by_path("assets://prop.ta") == std::optional<asset_id>(test_id(1)));

        // An update of the read-only content brings an asset with that uuid. Nobody can edit its meta and the
        // engine names its content by uuid, so the read-only source comes first whoever had the uuid before.
        CONJURE_REQUIRE_OK(content.write_file("kit.ta", bytes_of("engine kit")));
        write_committed_meta(content, "kit.ta", 1);
        core::result<scan_report> scanned = database.scan();
        CONJURE_REQUIRE_OK(scanned);
        CHECK(scanned.value().duplicateUuids == 1);
        CHECK(database.find_by_path("engine://kit.ta") == std::optional<asset_id>(test_id(1)));
        const std::optional<asset_id> project = database.find_by_path("assets://prop.ta");
        REQUIRE(project.has_value());
        CHECK(database.status_of(*project) == std::optional(asset_record_status::DUPLICATE_UUID));
        CHECK(logs.contains(core::log_level::WARN, "already owned by engine://kit.ta; excluded"));
    }
    TEST_CASE("asset_database - revision is new after every change to the records and left alone by reads") {
        pipeline_fixture fixture = {};
        asset_database &database = *fixture.database;
        u64 seen = database.revision();
        // Whether the number moved since the last call.
        const auto moved_on = [&database, &seen]() {
            const u64 now = database.revision();
            const bool moved = now != seen;
            seen = now;
            return moved;
        };

        fixture.write_source("a.ta", "sub Body\nA");
        CONJURE_REQUIRE_OK(database.scan());
        CHECK(moved_on());   // a record was added
        const asset_id a = fixture.id_of("a.ta");
        CONJURE_REQUIRE_OK(database.import_stale(fixture.jobs));
        CHECK(moved_on());   // it has a type now, and its sub-asset a record

        // Reading changes nothing, nor does an import with nothing to do.
        CHECK(database.records().size() == 2);
        CHECK(database.find(a).has_value());
        CHECK(database.find_by_path("assets://a.ta#Body").has_value());
        CHECK(database.asset_path_of(a).has_value());
        CHECK(database.status_of(a) == std::optional(asset_record_status::OK));
        CHECK(database.stale_ids().empty());
        CHECK_FALSE(database.is_stale(a));
        CONJURE_REQUIRE_OK(database.read_meta(a));
        core::result<import_report> nothing = database.import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(nothing);
        CHECK(nothing.value().sourcesImported == 0);
        CHECK_FALSE(moved_on());

        // Each kind of edit.
        fixture.write_source("b.ta", "B");
        core::result<asset_id> added = database.add_file("assets://b.ta");
        CONJURE_REQUIRE_OK(added);
        const asset_id b = added.value();
        CHECK(moved_on());   // added while the editor runs
        CONJURE_REQUIRE_OK(database.move_asset(a, "assets://moved/a.ta"));
        CHECK(moved_on());   // a new path
        asset_meta meta = database.read_meta(b).value();
        meta.importerId = "conjure.test.nope";
        CONJURE_REQUIRE_OK(database.write_meta(b, meta));
        CHECK(database.status_of(b) == std::optional(asset_record_status::NO_IMPORTER));
        CHECK(moved_on());   // a new status through its meta

        // A source that goes missing and comes back changes its status twice, and a second report of either
        // changes nothing.
        CONJURE_REQUIRE_OK(database.mark_source_missing(a));
        CHECK(moved_on());
        CONJURE_REQUIRE_OK(database.mark_source_missing(a));
        CHECK_FALSE(moved_on());
        CONJURE_REQUIRE_OK(database.mark_source_present(a));
        CHECK(moved_on());
        CONJURE_REQUIRE_OK(database.mark_source_present(a));
        CHECK_FALSE(moved_on());

        // Moved with its meta outside the editor: the record is the same one at a new path.
        CONJURE_REQUIRE_OK(database.mark_source_missing(a));
        CHECK(moved_on());
        move_outside_editor(*fixture.fileSystem, "assets/moved/a.ta", "assets/back/a.ta");
        core::result<asset_id> rebound = database.add_file("assets://back/a.ta");
        CONJURE_REQUIRE_OK(rebound);
        CHECK(rebound.value() == a);
        CHECK(moved_on());

        // A caller that holds the cycle check (hot reload, for a renamed folder) is given the new path at once
        // and the statuses of the cycle when the hold ends: each is a new number.
        fixture.write_source("c.ta", "c");
        fixture.write_source("d.ta", "d");
        fixture.scan_and_import();
        const asset_id c = fixture.id_of("c.ta");
        const asset_id d = fixture.id_of("d.ta");
        fixture.write_source("c.ta", "dep " + d.to_string() + "\nc");
        fixture.write_source("d.ta", "dep " + c.to_string() + "\nd");
        fixture.scan_and_import();
        REQUIRE(database.status_of(c) == std::optional(asset_record_status::CYCLIC_DEPENDENCY));
        move_outside_editor(*fixture.fileSystem, "assets/c.ta", "assets/moved/c.ta");
        CONJURE_REQUIRE_OK(database.mark_source_missing(c));
        CHECK(moved_on());
        database.hold_cycle_check();
        CONJURE_REQUIRE_OK(database.add_file("assets://moved/c.ta"));
        CHECK(moved_on());
        CHECK(database.status_of(c) == std::optional(asset_record_status::OK));
        database.release_cycle_check();
        CHECK(database.status_of(c) == std::optional(asset_record_status::CYCLIC_DEPENDENCY));
        CHECK(moved_on());

        CONJURE_REQUIRE_OK(database.delete_asset(b));
        CHECK(moved_on());   // a record removed
        CONJURE_REQUIRE_OK(database.scan());
        CHECK(moved_on());   // a scan gives a new number whether or not it found a change
    }

    TEST_CASE("asset_database - a moved file keeps its uuid") {
        pipeline_fixture fixture = {};
        fixture.write_source("old/a.ta", "A");
        fixture.scan_and_import();
        const asset_id id = fixture.id_of("old/a.ta");

        CONJURE_REQUIRE_OK(fixture.database->move_asset(id, "assets://new/renamed.ta"));
        CHECK(fixture.fileSystem->exists("assets/new/renamed.ta"));
        CHECK(fixture.fileSystem->exists("assets/new/renamed.ta.meta"));
        CHECK_FALSE(fixture.fileSystem->exists("assets/old/a.ta"));
        CHECK(fixture.id_of("new/renamed.ta") == id);
        CHECK_FALSE(fixture.database->find_by_path("assets://old/a.ta").has_value());
        CHECK(fixture.database->find(id)->displayName == "renamed");

        CONJURE_REQUIRE_OK(fixture.database->scan());
        CHECK(fixture.id_of("new/renamed.ta") == id);
        CHECK(fixture.database->record_count() == 1);
        CHECK(fixture.database->stale_ids().empty());

        CONJURE_CHECK_ERROR(fixture.database->move_asset(test_id(5), "assets://x.ta"), assets_error::NOT_FOUND);
        CONJURE_CHECK_ERROR(fixture.database->move_asset(id, "nowhere"), core::error_code::INVALID_ARGUMENT);
        CONJURE_CHECK_ERROR(fixture.database->move_asset(id, "other://x.ta"), assets_error::NOT_FOUND);
        CONJURE_CHECK_ERROR(
          fixture.database->move_asset(id, "assets://new/renamed.ta"),
          core::error_code::ALREADY_EXISTS
        );
    }

    TEST_CASE("regression - move_asset moves the meta first and leaves the pair together when it cannot") {
        pipeline_fixture fixture = {};
        fixture.write_source("old/a.ta", "A");
        fixture.scan_and_import();
        const asset_id id = fixture.id_of("old/a.ta");

        // A directory squats on the destination meta path: the meta rename fails before anything
        // moved, so the source, its meta and the record are untouched (the uuid stays reachable).
        CONJURE_REQUIRE_OK(fixture.fileSystem->create_directories("assets/new/renamed.ta.meta"));
        CONJURE_CHECK_ERROR(fixture.database->move_asset(id, "assets://new/renamed.ta"), assets_error::IO_ERROR);
        CHECK(fixture.fileSystem->exists("assets/old/a.ta"));
        CHECK(fixture.fileSystem->exists("assets/old/a.ta.meta"));
        CHECK_FALSE(fixture.fileSystem->exists("assets/new/renamed.ta"));
        CHECK(fixture.database->find(id)->relativePath == "old/a.ta");
        CHECK(fixture.id_of("old/a.ta") == id);

        CONJURE_REQUIRE_OK(fixture.database->scan());
        CHECK(fixture.id_of("old/a.ta") == id);
        CHECK(fixture.database->record_count() == 1);
    }

    TEST_CASE("regression - atomic-write temporaries in the assets tree are not sources") {
        pipeline_fixture fixture = {};
        fixture.write_source("a.ta", "A");
        CONJURE_REQUIRE_OK(fixture.fileSystem->write_file("assets/a.ta.meta.tmp-0123456789abcdef", bytes_of("{")));
        CONJURE_REQUIRE_OK(fixture.fileSystem->write_file("assets/b.ta.tmp", bytes_of("half written")));
        CONJURE_REQUIRE_OK(fixture.fileSystem->write_file("assets/c.tmp-ffff", bytes_of("half written")));

        core::result<scan_report> report = fixture.database->scan();
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().filesScanned == 1);
        CHECK(report.value().metasCreated == 1);
        CHECK(fixture.database->record_count() == 1);
        CHECK_FALSE(fixture.fileSystem->exists("assets/a.ta.meta.tmp-0123456789abcdef.meta"));
        CHECK_FALSE(fixture.fileSystem->exists("assets/b.ta.tmp.meta"));
        CHECK_FALSE(fixture.database->find_by_path("assets://a.ta.meta.tmp-0123456789abcdef").has_value());
        CHECK_FALSE(fixture.database->find_by_path("assets://b.ta.tmp").has_value());
        CHECK_FALSE(fixture.database->find_by_file_path("assets/c.tmp-ffff").has_value());
    }

    TEST_CASE("asset_database - contains, type_of and status_of agree with find") {
        pipeline_fixture fixture = {};
        fixture.write_source("a.ta", "A");
        fixture.write_source("nope.xyz", "no importer");
        CONJURE_REQUIRE_OK(fixture.database->scan());
        const asset_id a = fixture.id_of("a.ta");
        const asset_id nope = fixture.id_of("nope.xyz");

        CHECK(fixture.database->contains(a));
        CHECK_FALSE(fixture.database->contains(test_id(99)));
        CHECK_FALSE(fixture.database->type_of(a).has_value());   // not imported yet
        CHECK(fixture.database->status_of(a) == asset_record_status::OK);
        CHECK(fixture.database->status_of(nope) == asset_record_status::NO_IMPORTER);
        CHECK_FALSE(fixture.database->status_of(test_id(99)).has_value());
        CHECK_FALSE(fixture.database->type_of(test_id(99)).has_value());

        CONJURE_REQUIRE_OK(fixture.database->import_stale(fixture.jobs));
        CHECK(fixture.database->type_of(a) == asset_type_traits<test_asset>::id());
        CHECK(fixture.database->type_of(a) == fixture.database->find(a)->type);
        CHECK_FALSE(fixture.database->type_of(nope).has_value());
    }

    TEST_CASE("asset_database - mark_source_missing and mark_source_present switch a record without a scan") {
        pipeline_fixture fixture = {};
        fixture.write_source("robot.ta", "sub Body\nrobot");
        fixture.scan_and_import();
        const asset_id robot = fixture.id_of("robot.ta");
        const asset_id body = fixture.database->find_by_path("assets://robot.ta#Body").value();
        CHECK(fixture.database->stale_ids().empty());

        CONJURE_REQUIRE_OK(fixture.fileSystem->remove("assets/robot.ta"));
        CONJURE_REQUIRE_OK(fixture.database->mark_source_missing(body));   // a sub-asset marks its primary
        CHECK(fixture.database->status_of(robot) == asset_record_status::MISSING_SOURCE);
        CHECK(fixture.database->status_of(body) == asset_record_status::MISSING_SOURCE);
        CHECK(fixture.database->stale_ids().empty());
        core::result<import_report> imported = fixture.database->import(std::vector<asset_id>{robot}, fixture.jobs);
        CONJURE_REQUIRE_OK(imported);
        CHECK(imported.value().sourcesSkipped == 1);
        CONJURE_CHECK_ERROR(fixture.database->mark_source_present(robot), assets_error::NOT_FOUND);
        CONJURE_CHECK_ERROR(fixture.database->mark_source_missing(test_id(99)), assets_error::NOT_FOUND);

        // Back with new content: OK again, the children follow and the changed source is stale.
        fixture.write_source("robot.ta", "sub Body\nrobot v2");
        CONJURE_REQUIRE_OK(fixture.database->mark_source_present(robot));
        CHECK(fixture.database->status_of(robot) == asset_record_status::OK);
        CHECK(fixture.database->status_of(body) == asset_record_status::OK);
        CHECK(fixture.database->stale_ids() == std::vector<asset_id>{robot});
        CONJURE_REQUIRE_OK(fixture.database->mark_source_present(robot));   // idempotent
        CONJURE_REQUIRE_OK(fixture.database->import_stale(fixture.jobs));
        CHECK(text_of(fixture.cache().read(body).value().payload) == "Body:robot v2");

        // The snapshot carries the status, like a scan would.
        CONJURE_REQUIRE_OK(fixture.database->mark_source_missing(robot));
        asset_database reopened(*fixture.fileSystem, fixture.importers, fixture.manager->types());
        CONJURE_REQUIRE_OK(reopened.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(reopened.add_mount("engine", "engine"));
        CONJURE_REQUIRE_OK(reopened.open(".conjure/cache", "test"));
        CHECK(reopened.status_of(robot) == asset_record_status::MISSING_SOURCE);
    }

    TEST_CASE("regression - #382 restoring a missing source keeps its family and the optional original sidecar") {
        pipeline_fixture fixture = {};
        fixture.write_source("leaf.ta", "leaf");
        fixture.write_source("data.bin", "shared");
        fixture.write_source("top.ta", "dep-path leaf.ta\nside data.bin\nsub Part\nmodel");
        fixture.scan_and_import();
        const asset_id top = fixture.id_of("top.ta");
        const asset_id part = fixture.id_of("top.ta#Part");
        const asset_id leaf = fixture.id_of("leaf.ta");
        const auto previous = fixture.database->find(part);
        REQUIRE(previous.has_value());
        auto &files = *fixture.fileSystem;
        auto &database = *fixture.database;
        CONJURE_REQUIRE_OK(files.remove("assets/top.ta"));
        const auto meta = files.read_text_file("assets/top.ta.meta");
        CONJURE_REQUIRE_OK(meta);
        const std::string original = meta.value() + " \n";
        bool withMeta = true;
        SUBCASE("the watcher has yet to report the removal") {
            CONJURE_REQUIRE_OK(files.write_text_file("assets/top.ta.meta", original));
        }
        SUBCASE("the watcher marked the family and the sidecar was removed too") {
            CONJURE_REQUIRE_OK(database.mark_source_missing(top));
            CONJURE_REQUIRE_OK(files.remove("assets/top.ta.meta"));
            withMeta = false;
        }

        const auto backup = database.capture_missing_asset(top);
        CONJURE_REQUIRE_OK(backup);
        for (u32 pass = 0; pass < 2; ++pass) {
            CAPTURE(pass);
            CONJURE_REQUIRE_OK(database.delete_asset(top));
            CHECK_FALSE(database.find(part).has_value());
            CHECK_FALSE(files.exists("assets/top.ta.meta"));
            CONJURE_REQUIRE_OK(database.restore_missing_asset(top, "assets://top.ta", backup.value()));
            CHECK_FALSE(files.exists("assets/top.ta"));
            CHECK(files.exists("assets/top.ta.meta") == withMeta);
            if (withMeta) {
                const auto restored = files.read_text_file("assets/top.ta.meta");
                CONJURE_REQUIRE_OK(restored);
                CHECK(restored.value() == original);
            }
            const auto repeated = database.capture_missing_asset(top);
            CONJURE_REQUIRE_OK(repeated);
            CHECK(repeated.value() == backup.value());
        }

        asset_database reopened(files, fixture.importers, fixture.manager->types(), &fixture.jobs);
        CONJURE_REQUIRE_OK(reopened.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(reopened.add_mount("engine", "engine"));
        CONJURE_REQUIRE_OK(reopened.open(".conjure/cache", "test"));
        for (const auto *current : {&database, &reopened}) {
            CHECK(current->find_by_path("assets://top.ta") == top);
            CHECK(current->find_by_path("assets://top.ta#Part") == part);
            CHECK(current->status_of(top) == asset_record_status::MISSING_SOURCE);
            const auto child = current->find(part);
            REQUIRE(child.has_value());
            CHECK(child->status == asset_record_status::MISSING_SOURCE);
            CHECK(child->parentId == top);
            CHECK(child->type == previous->type);
            CHECK(child->payloadHash == previous->payloadHash);
            CHECK(current->dependencies_of(top) == std::vector<asset_id>{leaf});
            CHECK(current->dependents_of(leaf) == std::vector<asset_id>{top});
            CHECK(current->owners_of_side_file("assets://data.bin") == std::vector<asset_id>{top});
        }
    }

    TEST_CASE("regression - #396 a shared part path follows the asset that owns the source path") {
        pipeline_fixture fixture = {};
        fixture.write_source("car.ta", "sub Wheel\nold car");
        fixture.scan_and_import();
        const asset_id lost = fixture.id_of("car.ta");
        const asset_id oldWheel = fixture.id_of("car.ta#Wheel");
        auto &files = *fixture.fileSystem;
        auto &database = *fixture.database;
        CONJURE_REQUIRE_OK(files.remove("assets/car.ta"));
        CONJURE_REQUIRE_OK(files.remove("assets/car.ta.meta"));
        CONJURE_REQUIRE_OK(database.mark_source_missing(lost));

        fixture.write_source("car.ta", "sub Wheel\nnew car");
        fixture.scan_and_import();
        const asset_id owner = fixture.id_of("car.ta");
        REQUIRE(owner != lost);
        // Read the expected id from the new source's sidecar, independently of the part path lookup.
        const auto meta = database.read_meta(owner);
        CONJURE_REQUIRE_OK(meta);
        const asset_id wheel = CONJURE_REQUIRE_NOT_NULL(meta.value().find_sub_asset("Wheel")).id;
        REQUIRE(wheel != oldWheel);
        CHECK(database.find_by_path("assets://car.ta#Wheel") == wheel);
        CHECK(database.status_of(wheel) == asset_record_status::OK);
        CHECK(database.status_of(oldWheel) == asset_record_status::MISSING_SOURCE);
        CHECK(database.is_shadowed(oldWheel));

        SUBCASE("the replacement is still present") {}
        SUBCASE("both sources are now missing") {
            CONJURE_REQUIRE_OK(files.remove("assets/car.ta"));
            CONJURE_REQUIRE_OK(database.mark_source_missing(owner));
            CHECK(database.status_of(wheel) == asset_record_status::MISSING_SOURCE);
        }
        asset_database reopened(files, fixture.importers, fixture.manager->types());
        CONJURE_REQUIRE_OK(reopened.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(reopened.add_mount("engine", "engine"));
        CONJURE_REQUIRE_OK(reopened.open(".conjure/cache", "test"));
        CHECK(reopened.find_by_path("assets://car.ta") == owner);
        CHECK(reopened.find_by_path("assets://car.ta#Wheel") == wheel);
        CHECK(reopened.status_of(oldWheel) == asset_record_status::MISSING_SOURCE);

        const auto backup = database.capture_missing_asset(lost);
        CONJURE_REQUIRE_OK(backup);
        for (u32 pass = 0; pass < 2; ++pass) {
            CAPTURE(pass);
            CONJURE_REQUIRE_OK(database.delete_asset(lost));
            CHECK(database.find_by_path("assets://car.ta#Wheel") == wheel);
            CONJURE_REQUIRE_OK(database.restore_missing_asset(lost, "assets://car.ta", backup.value()));
            CHECK(database.find_by_path("assets://car.ta") == owner);
            CHECK(database.find_by_path("assets://car.ta#Wheel") == wheel);
            CHECK(database.status_of(oldWheel) == asset_record_status::MISSING_SOURCE);
        }
    }

    TEST_CASE("regression - #391 taking up a repaired meta agrees with starting again from the same files") {
        pipeline_fixture fixture = {};
        auto &database = *fixture.database;
        auto &files = *fixture.fileSystem;
        fixture.write_source("first.ta", "first");
        fixture.write_source("second.ta", "second");
        fixture.write_source("robot.ta", "dep-path first.ta\nsub Body\nrobot");
        fixture.scan_and_import();
        const asset_id robot = fixture.id_of("robot.ta");
        const asset_id body = fixture.id_of("robot.ta#Body");
        auto meta = database.read_meta(robot);
        CONJURE_REQUIRE_OK(meta);
        REQUIRE(meta.value().subAssets.size() == 1);
        CONJURE_REQUIRE_OK(files.write_file("assets/robot.ta.meta", bytes_of("<<<<<<< ours\n")));
        CONJURE_REQUIRE_OK(database.scan());
        const asset_id transient = fixture.id_of("robot.ta");
        REQUIRE(database.status_of(transient) == asset_record_status::META_INVALID);
        REQUIRE(database.status_of(robot) == asset_record_status::MISSING_SOURCE);
        CONJURE_CHECK_ERROR(database.add_file("assets://robot.ta"), assets_error::META_INVALID);
        CHECK(fixture.id_of("robot.ta") == transient);
        const auto untouched = files.read_text_file("assets/robot.ta.meta");
        CONJURE_REQUIRE_OK(untouched);
        CHECK(untouched.value() == "<<<<<<< ours\n");

        SUBCASE("the original returns") {
            CHECK(meta.value().id == robot);
        }
        SUBCASE("a repaired meta leaves the importer to the extension") {
            meta.value().importerId.clear();
        }
        SUBCASE("a different asset at the same path has its own part") {
            meta.value().id = test_id(700);
            meta.value().subAssets.front().id = test_id(701);
        }
        SUBCASE("the new primary keeps the part listed in the repaired meta") {
            meta.value().id = test_id(702);
        }
        fixture.write_source("robot.ta", "dep-path second.ta\nsub Body\nrobot v2");
        CONJURE_REQUIRE_OK(write_asset_meta(files, "assets/robot.ta.meta", meta.value()));

        // Make the control from the snapshot *before* the live repair writes it. A bad repair must not
        // seed both databases with the same mistake. Keep the cache and importer inputs independent too.
        core::vfs::memory_file_system copy = {};
        for (const auto &[path, text] : file_contents(files)) {
            CONJURE_REQUIRE_OK(copy.write_file(path, bytes_of(text)));
        }
        asset_database restarted(copy, fixture.importers, fixture.manager->types(), &fixture.jobs);
        CONJURE_REQUIRE_OK(restarted.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(restarted.add_mount("engine", "engine"));
        CONJURE_REQUIRE_OK(restarted.open(".conjure/cache", "test"));
        CONJURE_REQUIRE_OK(restarted.scan());
        CONJURE_REQUIRE_OK(restarted.import_stale(fixture.jobs));

        const auto added = database.add_file("assets://robot.ta");
        CONJURE_REQUIRE_OK(added);
        CHECK(added.value() == meta.value().id);
        CHECK_FALSE(database.contains(transient));
        const auto cooked = database.import(std::array{added.value()}, fixture.jobs);
        CONJURE_REQUIRE_OK(cooked);
        REQUIRE(cooked.value().sourcesImported == 1);
        CHECK(fixture.id_of("robot.ta#Body") == meta.value().subAssets.front().id);
        CHECK(database.dependencies_of(added.value()) == std::vector<asset_id>{fixture.id_of("second.ta")});
        CHECK(database.record_count() == restarted.record_count());
        for (const asset_record &expected : restarted.records()) {
            const auto path = restarted.asset_path_of(expected.id);
            REQUIRE(path.has_value());
            CAPTURE(*path);
            const auto actual = database.find(expected.id);
            REQUIRE(actual.has_value());
            CHECK(actual->status == expected.status);
            CHECK(actual->parentId == expected.parentId);
            CHECK(actual->subPath == expected.subPath);
            CHECK(actual->importerId == expected.importerId);
            CHECK(actual->settingsHash == expected.settingsHash);
            CHECK(database.asset_path_of(expected.id) == path);
            CHECK(database.file_path_of(expected.id) == restarted.file_path_of(expected.id));
            CHECK(database.find_by_path(*path) == restarted.find_by_path(*path));
            CHECK(database.dependencies_of(expected.id) == restarted.dependencies_of(expected.id));
            CHECK(database.dependents_of(expected.id) == restarted.dependents_of(expected.id));
        }
        CHECK(database.status_of(body) == restarted.status_of(body));
    }

    TEST_CASE("regression - #391 a failed importer write leaves the repair retryable and equal to a restart") {
        using operation = probe_file_system::operation;
        pipeline_fixture fixture(PROBED_DATABASE);
        auto &database = *fixture.database;
        auto &files = *fixture.fileSystem;
        fixture.write_source("paint.ta", "paint");
        fixture.write_source("robot.ta", "dep-path paint.ta\nsub Body\nrobot");
        fixture.scan_and_import();
        const auto robot = fixture.id_of("robot.ta");
        const auto body = fixture.id_of("robot.ta#Body");
        auto repaired = database.read_meta(robot);
        CONJURE_REQUIRE_OK(repaired);
        REQUIRE(repaired.value().subAssets.size() == 1);
        CONJURE_REQUIRE_OK(files.write_file("assets/robot.ta.meta", bytes_of("<<<<<<< ours\n")));
        CONJURE_REQUIRE_OK(database.scan());
        const auto transient = fixture.id_of("robot.ta");
        REQUIRE(database.status_of(transient) == asset_record_status::META_INVALID);
        repaired.value().importerId.clear();
        SUBCASE("the old owner returns") {
            CHECK(repaired.value().id == robot);
        }
        SUBCASE("the repair names a new family") {
            repaired.value().id = test_id(703);
            repaired.value().subAssets.front().id = test_id(704);
        }
        CONJURE_REQUIRE_OK(write_asset_meta(files, "assets/robot.ta.meta", repaired.value()));
        const auto before = file_contents(files);
        const auto revision = database.revision();
        fixture.probe.fail_call(operation::WRITE_FILE_ATOMIC, "robot.ta.meta", 1);
        CONJURE_CHECK_ERROR(
          database.add_file("assets://robot.ta", meta_policy::REQUIRE_EXISTING), assets_error::IO_ERROR
        );
        CHECK(database.revision() == revision);
        CHECK(file_contents(files) == before);
        CHECK(fixture.id_of("robot.ta") == transient);
        CHECK(database.status_of(robot) == asset_record_status::MISSING_SOURCE);
        CHECK(database.status_of(body) == asset_record_status::MISSING_SOURCE);

        core::vfs::memory_file_system copy = {};
        for (const auto &[path, text] : before) {
            CONJURE_REQUIRE_OK(copy.write_file(path, bytes_of(text)));
        }
        asset_database restarted(copy, fixture.importers, fixture.manager->types(), &fixture.jobs);
        CONJURE_REQUIRE_OK(restarted.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(restarted.add_mount("engine", "engine"));
        CONJURE_REQUIRE_OK(restarted.open(".conjure/cache", "test"));
        CONJURE_REQUIRE_OK(restarted.scan());
        CONJURE_REQUIRE_OK(restarted.import_stale(fixture.jobs));

        const auto added = database.add_file("assets://robot.ta", meta_policy::REQUIRE_EXISTING);
        CONJURE_REQUIRE_OK(added);
        CHECK(added.value() == repaired.value().id);
        CONJURE_REQUIRE_OK(database.import(std::array{added.value()}, fixture.jobs));
        CHECK_FALSE(database.contains(transient));
        CHECK(database.status_of(added.value()) == asset_record_status::OK);
        CHECK(fixture.id_of("robot.ta#Body") == repaired.value().subAssets.front().id);
        CHECK(database.record_count() == restarted.record_count());
        for (const auto &expected : restarted.records()) {
            const auto actual = database.find(expected.id);
            REQUIRE(actual.has_value());
            CHECK(actual->status == expected.status);
            CHECK(actual->importerId == expected.importerId);
            CHECK(actual->settingsHash == expected.settingsHash);
            CHECK(actual->parentId == expected.parentId);
            CHECK(actual->subPath == expected.subPath);
            const auto path = restarted.asset_path_of(expected.id);
            REQUIRE(path.has_value());
            CHECK(database.asset_path_of(expected.id) == path);
            CHECK(database.file_path_of(expected.id) == restarted.file_path_of(expected.id));
            CHECK(database.find_by_path(*path) == restarted.find_by_path(*path));
            CHECK(database.dependencies_of(expected.id) == restarted.dependencies_of(expected.id));
            CHECK(database.dependents_of(expected.id) == restarted.dependents_of(expected.id));
        }
    }

    TEST_CASE("regression - #391 importer selection leaves a sidecar changed during hashing alone") {
        using operation = probe_file_system::operation;
        pipeline_fixture fixture(PROBED_DATABASE);
        auto &database = *fixture.database;
        auto &files = *fixture.fileSystem;
        fixture.write_source("robot.ta", "robot");
        CONJURE_REQUIRE_OK(files.write_file("assets/robot.ta.meta", bytes_of("{")));
        CONJURE_REQUIRE_OK(database.scan());
        const auto transient = fixture.id_of("robot.ta");
        asset_meta repaired = {};
        repaired.id = test_id(705);
        CONJURE_REQUIRE_OK(write_asset_meta(files, "assets/robot.ta.meta", repaired));
        fixture.probe.reset_counts();
        SUBCASE("the sidecar disappears") {
            fixture.probe.before_call(operation::READ_FILE, 1, [&files]() {
                CONJURE_REQUIRE_OK(files.remove("assets/robot.ta.meta"));
            });
            CONJURE_CHECK_ERROR(
              database.add_file("assets://robot.ta", meta_policy::REQUIRE_EXISTING), assets_error::NOT_FOUND
            );
            CHECK_FALSE(files.exists("assets/robot.ta.meta"));
        }
        SUBCASE("a different repair takes its place") {
            asset_meta replacement = {};
            replacement.id = test_id(706);
            fixture.probe.before_call(operation::READ_FILE, 1, [&files, &replacement]() {
                CONJURE_REQUIRE_OK(write_asset_meta(files, "assets/robot.ta.meta", replacement));
            });
            CONJURE_CHECK_ERROR(
              database.add_file("assets://robot.ta", meta_policy::REQUIRE_EXISTING), assets_error::IO_ERROR
            );
            const auto current = files.read_text_file("assets/robot.ta.meta");
            CONJURE_REQUIRE_OK(current);
            CHECK(current.value() == serialize_asset_meta(replacement));
        }
        CHECK(fixture.probe.count(operation::WRITE_FILE_ATOMIC, "robot.ta.meta") == 0);
        CHECK(fixture.id_of("robot.ta") == transient);
        CHECK_FALSE(database.contains(repaired.id));
    }

    TEST_CASE("regression - #391 an excluded source never pins an importer into a refused meta") {
        pipeline_fixture fixture = {};
        auto &database = *fixture.database;
        auto &files = *fixture.fileSystem;
        fixture.write_source("owner.ta", "owner");
        fixture.scan_and_import();
        const auto owner = fixture.id_of("owner.ta");
        fixture.write_source("copy.ta", "copy");
        asset_meta duplicate = {};
        duplicate.id = owner;
        CONJURE_REQUIRE_OK(write_asset_meta(files, "assets/copy.ta.meta", duplicate));
        CONJURE_REQUIRE_OK(database.scan());
        const auto before = file_contents(files);
        CONJURE_CHECK_ERROR(database.add_file("assets://copy.ta"), assets_error::DUPLICATE_UUID);
        CHECK(file_contents(files) == before);
        duplicate.id = test_id(391);
        CONJURE_REQUIRE_OK(write_asset_meta(files, "assets/copy.ta.meta", duplicate));
        const auto added = database.add_file("assets://copy.ta");
        CONJURE_REQUIRE_OK(added);
        CHECK(added.value() == duplicate.id);
        const auto accepted = database.read_meta(added.value());
        CONJURE_REQUIRE_OK(accepted);
        CHECK(accepted.value().importerId == test_importer::ID);
        CHECK(database.status_of(added.value()) == asset_record_status::OK);
    }

    TEST_CASE("regression - #391 a copy cannot claim a conflicted source between removing and replacing its meta") {
        pipeline_fixture fixture = {};
        auto &files = *fixture.fileSystem;
        auto &database = *fixture.database;
        fixture.write_source("model.ta", "model");
        fixture.scan_and_import();
        const auto model = fixture.id_of("model.ta");
        copy_outside_editor(files, "assets/model.ta", "assets/copy.ta");
        CONJURE_REQUIRE_OK(files.write_file("assets/model.ta.meta", bytes_of("<<<<<<< ours\n")));
        CONJURE_REQUIRE_OK(database.scan());
        REQUIRE(database.status_of(model) == asset_record_status::MISSING_SOURCE);
        CONJURE_REQUIRE_OK(files.remove("assets/model.ta.meta"));
        CONJURE_CHECK_ERROR(database.add_file("assets://copy.ta"), assets_error::DUPLICATE_UUID);
        CHECK(database.asset_path_of(model) == std::optional<std::string>("assets://model.ta"));
        CHECK_FALSE(files.exists("assets/model.ta.meta"));
    }

    TEST_CASE("regression - #396 a part only the missing source had remains visible by path") {
        pipeline_fixture fixture = {};
        fixture.write_source("car.ta", "sub Wheel\nold car");
        fixture.scan_and_import();
        const asset_id lost = fixture.id_of("car.ta");
        const asset_id oldWheel = fixture.id_of("car.ta#Wheel");
        CONJURE_REQUIRE_OK(fixture.fileSystem->remove("assets/car.ta"));
        CONJURE_REQUIRE_OK(fixture.fileSystem->remove("assets/car.ta.meta"));
        CONJURE_REQUIRE_OK(fixture.database->mark_source_missing(lost));
        fixture.write_source("car.ta", "sub Door\nnew car");
        fixture.scan_and_import();

        CHECK(fixture.id_of("car.ta") != lost);
        CHECK(fixture.id_of("car.ta#Wheel") == oldWheel);
        CHECK(fixture.database->status_of(oldWheel) == asset_record_status::MISSING_SOURCE);
        CHECK_FALSE(fixture.database->is_shadowed(oldWheel));
        CHECK(fixture.database->status_of(fixture.id_of("car.ta#Door")) == asset_record_status::OK);
    }

    TEST_CASE("regression - #382 a missing asset beside another one at its path is only its records") {
        pipeline_fixture fixture = {};
        fixture.write_source("top.ta", "sub Part\nmodel");
        fixture.scan_and_import();
        const asset_id lost = fixture.id_of("top.ta");
        const asset_id part = fixture.id_of("top.ta#Part");
        auto &files = *fixture.fileSystem;
        auto &database = *fixture.database;
        CHECK_FALSE(database.is_shadowed(lost));
        CONJURE_REQUIRE_OK(files.remove("assets/top.ta"));
        CONJURE_REQUIRE_OK(files.remove("assets/top.ta.meta"));
        CONJURE_REQUIRE_OK(database.mark_source_missing(lost));
        CHECK_FALSE(database.is_shadowed(lost));   // nothing has its path yet
        fixture.write_source("top.ta", "sub Part\nnew work");
        fixture.scan_and_import();
        const asset_id owner = fixture.id_of("top.ta");
        REQUIRE(owner != lost);
        const auto meta = files.read_text_file("assets/top.ta.meta");
        CONJURE_REQUIRE_OK(meta);
        bool live = true;
        SUBCASE("the other asset has its file") {}
        SUBCASE("the other asset lost its file too") {
            CONJURE_REQUIRE_OK(files.remove("assets/top.ta"));
            CONJURE_REQUIRE_OK(database.mark_source_missing(owner));
            live = false;
        }
        CHECK(database.is_shadowed(lost));
        CHECK_FALSE(database.is_shadowed(owner));

        const auto backup = database.capture_missing_asset(lost);
        CONJURE_REQUIRE_OK(backup);
        for (u32 pass = 0; pass < 2; ++pass) {
            CAPTURE(pass);
            CONJURE_REQUIRE_OK(database.delete_asset(lost));
            CHECK_FALSE(database.contains(lost));
            CHECK_FALSE(database.contains(part));
            const asset_id ownPart = fixture.id_of("top.ta#Part");
            const auto after = files.read_text_file("assets/top.ta.meta");
            CONJURE_REQUIRE_OK(after);
            CHECK(after.value() == meta.value());
            CHECK(files.exists("assets/top.ta") == live);

            CONJURE_REQUIRE_OK(database.restore_missing_asset(lost, "assets://top.ta", backup.value()));
            CHECK(database.is_shadowed(lost));
            CHECK(database.status_of(part) == asset_record_status::MISSING_SOURCE);
            CHECK(database.find_by_path("assets://top.ta") == owner);
            CHECK(database.find_by_path("assets://top.ta#Part") == ownPart);
            CHECK(files.exists("assets/top.ta") == live);
        }
        // A backup that claims both the record alone and a sidecar is none of this database's.
        auto damaged = backup.value();
        damaged.front() = std::byte{2};
        CONJURE_REQUIRE_OK(database.delete_asset(lost));
        CHECK_FALSE(database.restore_missing_asset(lost, "assets://top.ta", damaged).has_value());
    }

    TEST_CASE("regression - #382 a missing asset never overwrites files or takes an id back from a new owner") {
        pipeline_fixture fixture(PROBED_DATABASE);
        fixture.write_source("top.ta", "sub Part\nmodel");
        fixture.scan_and_import();
        const asset_id top = fixture.id_of("top.ta");
        const asset_id part = fixture.id_of("top.ta#Part");
        auto &files = *fixture.fileSystem;
        auto &database = *fixture.database;
        CHECK_FALSE(database.capture_missing_asset(top).has_value());
        CONJURE_REQUIRE_OK(files.remove("assets/top.ta"));
        CHECK_FALSE(database.capture_missing_asset(part).has_value());
        auto backup = database.capture_missing_asset(top);
        CONJURE_REQUIRE_OK(backup);
        CONJURE_REQUIRE_OK(database.delete_asset(top));
        std::string_view path = "assets://top.ta";
        SUBCASE("a new source") {
            fixture.write_source("top.ta", "new work");
        }
        SUBCASE("a new sidecar") {
            write_committed_meta(files, "assets/top.ta", 567);
        }
        SUBCASE("a different primary holds the old child's id") {
            fixture.write_source("new.ta", "another model");
            asset_meta other = {};
            other.id = part;
            CONJURE_REQUIRE_OK(write_asset_meta(files, "assets/new.ta.meta", other));
            CONJURE_REQUIRE_OK(database.add_file("assets://new.ta"));
        }
        SUBCASE("a different path") {
            path = "assets://different.ta";
        }
        SUBCASE("the saved record is truncated") {
            backup.value().pop_back();
        }
        SUBCASE("the write is refused") {
            fixture.probe.fail_call(probe_file_system::operation::WRITE_FILE_ATOMIC, "top.ta.meta", 1);
        }
        const auto before = file_contents(files);
        const u64 revision = database.revision();
        CHECK_FALSE(database.restore_missing_asset(top, path, backup.value()).has_value());
        CHECK_FALSE(database.find(top).has_value());
        CHECK(database.revision() == revision);
        CHECK(file_contents(files) == before);
    }

    TEST_CASE("regression - #382 capture refuses an unrelated or broken sidecar before deleting anything") {
        pipeline_fixture fixture = {};
        fixture.write_source("top.ta", "model");
        fixture.scan_and_import();
        const asset_id top = fixture.id_of("top.ta");
        CONJURE_REQUIRE_OK(fixture.fileSystem->remove("assets/top.ta"));
        SUBCASE("the sidecar names another primary") {
            write_committed_meta(*fixture.fileSystem, "assets/top.ta", 891);
        }
        SUBCASE("a retained sub-asset id now belongs to another primary") {
            fixture.write_source("other.ta", "other");
            const auto other = fixture.database->add_file("assets://other.ta");
            CONJURE_REQUIRE_OK(other);
            auto saved = fixture.database->read_meta(top);
            CONJURE_REQUIRE_OK(saved);
            saved.value().subAssets.push_back({.subPath = "lost", .id = other.value()});
            CONJURE_REQUIRE_OK(write_asset_meta(*fixture.fileSystem, "assets/top.ta.meta", saved.value()));
        }
        SUBCASE("the sidecar is empty") {
            CONJURE_REQUIRE_OK(fixture.fileSystem->write_file("assets/top.ta.meta", {}));
        }
        const auto before = file_contents(*fixture.fileSystem);
        CHECK_FALSE(fixture.database->capture_missing_asset(top).has_value());
        CHECK(file_contents(*fixture.fileSystem) == before);
    }

    TEST_CASE("regression - cycle detection handles a long chain with and without a closing edge") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        constexpr u32 LENGTH = 200;
        for (u32 index = 0; index < LENGTH; ++index) {
            fixture.write_source("chain/" + std::to_string(index) + ".ta", "link");
        }
        CONJURE_REQUIRE_OK(fixture.database->scan());
        std::vector<asset_id> ids = {};
        for (u32 index = 0; index < LENGTH; ++index) {
            ids.push_back(fixture.id_of("chain/" + std::to_string(index) + ".ta"));
        }

        // 0 -> 1 -> 2 -> ... -> LENGTH-1 -> 0: one strongly connected component of LENGTH members.
        for (u32 index = 0; index < LENGTH; ++index) {
            const asset_id next = ids[(index + 1) % LENGTH];
            fixture.write_source("chain/" + std::to_string(index) + ".ta", "dep " + next.to_string() + "\nlink");
        }
        fixture.scan_and_import();
        for (u32 index = 0; index < LENGTH; ++index) {
            CAPTURE(index);
            CHECK(fixture.database->status_of(ids[index]) == asset_record_status::CYCLIC_DEPENDENCY);
        }

        // Cutting the closing edge turns it into a plain chain: nothing is cyclic any more.
        fixture.write_source("chain/" + std::to_string(LENGTH - 1) + ".ta", "end");
        fixture.scan_and_import();
        for (u32 index = 0; index < LENGTH; ++index) {
            CAPTURE(index);
            CHECK(fixture.database->status_of(ids[index]) == asset_record_status::OK);
        }
        const std::vector<asset_id> roots = {ids[0]};
        core::result<std::vector<asset_id>> closure = fixture.database->dependency_closure(roots);
        CONJURE_REQUIRE_OK(closure);
        CHECK(closure.value().size() == LENGTH);
        std::vector<asset_id> dependents = {};
        fixture.database->collect_dependents(std::vector<asset_id>{ids[LENGTH - 1]}, dependents);
        CHECK(dependents.size() == LENGTH);
    }

    TEST_CASE("asset_database - a removed source becomes MISSING_SOURCE and its record stays") {
        pipeline_fixture fixture = {};
        fixture.write_source("a.ta", "A");
        fixture.scan_and_import();
        const asset_id id = fixture.id_of("a.ta");
        CONJURE_REQUIRE_OK(fixture.fileSystem->remove("assets/a.ta"));
        CONJURE_REQUIRE_OK(fixture.fileSystem->remove("assets/a.ta.meta"));

        core::result<scan_report> report = fixture.database->scan();
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().recordsRemoved == 1);
        const std::optional<asset_record> record = fixture.database->find(id);
        REQUIRE(record.has_value());
        CHECK(record->status == asset_record_status::MISSING_SOURCE);
        CHECK(fixture.database->stale_ids().empty());
        core::result<import_report> imported = fixture.database->import(std::vector<asset_id>{id}, fixture.jobs);
        CONJURE_REQUIRE_OK(imported);
        CHECK(imported.value().sourcesSkipped == 1);

        CONJURE_REQUIRE_OK(fixture.database->scan());
        CHECK(fixture.database->find(id)->status == asset_record_status::MISSING_SOURCE);
    }

    TEST_CASE("asset_database - a uuid change in an existing meta is refused") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        fixture.write_source("a.ta", "A");
        fixture.scan_and_import();
        const asset_id original = fixture.id_of("a.ta");

        core::result<asset_meta> meta = fixture.database->read_meta(original);
        CONJURE_REQUIRE_OK(meta);
        asset_meta edited = meta.value();
        edited.id = test_id(77);
        CONJURE_CHECK_ERROR(fixture.database->write_meta(original, edited), core::error_code::INVALID_ARGUMENT);
        CHECK(logs.count(core::log_level::ERR) == 1);

        CONJURE_REQUIRE_OK(write_asset_meta(*fixture.fileSystem, "assets/a.ta.meta", edited));
        CONJURE_REQUIRE_OK(fixture.database->scan());
        CHECK(fixture.id_of("a.ta") == original);
        CHECK_FALSE(fixture.database->find(test_id(77)).has_value());
        CHECK(logs.count(core::log_level::ERR) == 2);
        CHECK(logs.contains(core::log_level::ERR, "uuid changed"));
    }

    TEST_CASE("asset_database - forward and reverse graphs, collect_dependents order and dedup") {
        pipeline_fixture fixture = {};
        fixture.write_source("leaf.ta", "leaf");
        fixture.write_source("mid.ta", "dep-path leaf.ta\nmid");
        fixture.write_source("top.ta", "dep-path mid.ta\ndep-path leaf.ta\ntop");
        fixture.write_source("alone.ta", "alone");
        fixture.scan_and_import();
        const asset_id leaf = fixture.id_of("leaf.ta");
        const asset_id mid = fixture.id_of("mid.ta");
        const asset_id top = fixture.id_of("top.ta");

        CHECK(fixture.database->dependencies_of(leaf).empty());
        CHECK(fixture.database->dependencies_of(mid) == std::vector<asset_id>{leaf});
        std::vector<asset_id> topDeps = fixture.database->dependencies_of(top);
        std::sort(topDeps.begin(), topDeps.end());
        std::vector<asset_id> expected = {mid, leaf};
        std::sort(expected.begin(), expected.end());
        CHECK(topDeps == expected);

        std::vector<asset_id> leafDependents = fixture.database->dependents_of(leaf);
        std::sort(leafDependents.begin(), leafDependents.end());
        std::vector<asset_id> expectedDependents = {mid, top};
        std::sort(expectedDependents.begin(), expectedDependents.end());
        CHECK(leafDependents == expectedDependents);
        CHECK(fixture.database->dependents_of(top).empty());
        CHECK(fixture.database->dependents_of(test_id(99)).empty());

        std::vector<asset_id> ordered = {};
        fixture.database->collect_dependents(std::vector<asset_id>{leaf}, ordered);
        REQUIRE(ordered.size() == 3);
        CHECK(ordered[0] == leaf);
        CHECK(std::find(ordered.begin(), ordered.end(), mid) < std::find(ordered.begin(), ordered.end(), top));
        CHECK(std::count(ordered.begin(), ordered.end(), top) == 1);

        ordered.clear();
        fixture.database->collect_dependents(std::vector<asset_id>{mid, leaf}, ordered);
        CHECK(ordered.size() == 3);
        CHECK(ordered[0] == mid);
        CHECK(ordered[1] == leaf);
        CHECK(ordered[2] == top);
    }

    TEST_CASE("asset_database - dependency_closure covers the reachable set and rejects unknown roots") {
        pipeline_fixture fixture = {};
        fixture.write_source("leaf.ta", "leaf");
        fixture.write_source("mid.ta", "dep-path leaf.ta\nmid");
        fixture.write_source("top.ta", "dep-path mid.ta\ntop");
        fixture.write_source("alone.ta", "alone");
        fixture.scan_and_import();
        const asset_id leaf = fixture.id_of("leaf.ta");
        const asset_id mid = fixture.id_of("mid.ta");
        const asset_id top = fixture.id_of("top.ta");

        core::result<std::vector<asset_id>> closure = fixture.database->dependency_closure(std::vector<asset_id>{top});
        CONJURE_REQUIRE_OK(closure);
        std::vector<asset_id> expected = {top, mid, leaf};
        std::sort(expected.begin(), expected.end());
        CHECK(closure.value() == expected);
        CHECK(std::is_sorted(closure.value().begin(), closure.value().end()));

        core::result<std::vector<asset_id>> fromMid = fixture.database->dependency_closure(std::vector<asset_id>{mid});
        CONJURE_REQUIRE_OK(fromMid);
        CHECK(fromMid.value().size() == 2);
        CONJURE_CHECK_ERROR(
          fixture.database->dependency_closure(std::vector<asset_id>{test_id(99)}),
          assets_error::NOT_FOUND
        );
        core::result<std::vector<asset_id>> empty = fixture.database->dependency_closure({});
        CONJURE_REQUIRE_OK(empty);
        CHECK(empty.value().empty());
    }

    TEST_CASE("asset_database - dependency cycles are detected and flagged") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        fixture.write_source("a.ta", "a");
        fixture.write_source("b.ta", "b");
        fixture.write_source("c.ta", "c");
        fixture.scan_and_import();
        const asset_id a = fixture.id_of("a.ta");
        const asset_id b = fixture.id_of("b.ta");
        const asset_id c = fixture.id_of("c.ta");

        fixture.write_source("a.ta", "dep " + b.to_string() + "\na");
        fixture.write_source("b.ta", "dep " + a.to_string() + "\nb");
        fixture.write_source("c.ta", "dep " + a.to_string() + "\nc");
        fixture.scan_and_import();
        CHECK(fixture.database->find(a)->status == asset_record_status::CYCLIC_DEPENDENCY);
        CHECK(fixture.database->find(b)->status == asset_record_status::CYCLIC_DEPENDENCY);
        CHECK(fixture.database->find(c)->status == asset_record_status::OK);
        CHECK(logs.contains(core::log_level::WARN, "dependency cycle"));

        fixture.write_source("b.ta", "b alone");
        fixture.scan_and_import();
        CHECK(fixture.database->find(a)->status == asset_record_status::OK);
        CHECK(fixture.database->find(b)->status == asset_record_status::OK);
    }

    TEST_CASE("asset_database - the warning of a long dependency cycle names its first ten files and counts the rest") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        constexpr u32 LENGTH = 12;
        const auto name_of = [](u32 index) { return std::format("ring{:02}.ta", index % LENGTH); };
        for (u32 index = 0; index < LENGTH; ++index) {
            fixture.write_source(name_of(index), std::format("dep-path {}\nlink", name_of(index + 1)));
        }
        fixture.scan_and_import();
        std::string loop = {};
        for (u32 index = 0; index < 10; ++index) {
            loop += std::format("'assets://{}' -> ", name_of(index));
        }
        loop += "(2 more) -> 'assets://ring00.ta'. ";
        CHECK(logs.contains(core::log_level::WARN, "can never load: " + loop));
    }

    TEST_CASE("asset_database - side files are hashed and their owners are known") {
        pipeline_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.fileSystem->write_file("assets/models/robot.bin", bytes_of("bin")));
        fixture.write_source("models/robot.ta", "side robot.bin\nrobot");
        fixture.write_source("models/other.ta", "side robot.bin\nother");
        fixture.scan_and_import();
        const asset_id robot = fixture.id_of("models/robot.ta");
        const asset_id other = fixture.id_of("models/other.ta");

        std::vector<asset_id> owners = fixture.database->owners_of_side_file("assets://models/robot.bin");
        std::sort(owners.begin(), owners.end());
        std::vector<asset_id> expected = {robot, other};
        std::sort(expected.begin(), expected.end());
        CHECK(owners == expected);
        CHECK(fixture.database->owners_of_side_file("assets://models/nope.bin").empty());

        // The side file is part of the source hash: changing it makes both owners stale, nothing else.
        const u64 hashBefore = fixture.database->find(robot)->sourceHash;
        CONJURE_REQUIRE_OK(fixture.fileSystem->write_file("assets/models/robot.bin", bytes_of("bin v2")));
        CONJURE_REQUIRE_OK(fixture.database->scan());
        CHECK(fixture.database->find(robot)->sourceHash != hashBefore);
        std::vector<asset_id> stale = fixture.database->stale_ids();
        std::sort(stale.begin(), stale.end());
        CHECK(stale == expected);
    }

    TEST_CASE("asset_database - a follow-up warning belongs only to the import that produced it") {
        pipeline_fixture fixture = {};
        fixture.write_source("robot.ta", "sub Body\nwarn first\nrobot");
        fixture.scan_and_import();
        const auto id = fixture.id_of("robot.ta");
        const auto attempt = fixture.database->last_import(id).attempt;
        fixture.database->add_import_warning(id, attempt, "second");
        const std::vector<std::string> both = {"first", "second"};
        CHECK(fixture.database->last_import(fixture.id_of("robot.ta#Body")).warnings == both);
        fixture.write_source("robot.ta", "no problem");
        CONJURE_REQUIRE_OK(fixture.database->import(std::array{id}, fixture.jobs));
        fixture.database->add_import_warning(id, attempt, "stale");
        CHECK(fixture.database->last_import(id).warnings.empty());
    }

    TEST_CASE("asset_database - last import messages follow the source until its next import") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        fixture.write_source("robot.ta", "sub Body\nwarn first\nwarn second\nrobot");
        fixture.write_source("other.ta", "other");
        fixture.scan_and_import();
        const asset_id robot = fixture.id_of("robot.ta");
        const asset_id body = fixture.id_of("robot.ta#Body");
        const asset_id other = fixture.id_of("other.ta");
        const std::vector<std::string> warnings = {"first", "second"};
        CHECK(fixture.database->last_import(body).warnings == warnings);
        CHECK(fixture.database->last_import(robot).warnings == warnings);
        CHECK(fixture.database->last_import(other).warnings.empty());
        CHECK(fixture.database->last_import(test_id(99)).failure.empty());

        fixture.write_source("robot.ta", "fail");
        const auto failed = fixture.database->import(std::array{robot}, fixture.jobs);
        CONJURE_REQUIRE_OK(failed);
        CHECK(failed.value().sourcesFailed == 1);
        const import_diagnostics problem = fixture.database->last_import(body);
        CHECK(problem.attempt != 0);
        CHECK(problem.failure == "source asked to fail");
        CHECK(problem.warnings.empty());

        // A scan rebuilds the records. Another import replaces the log, but the problem still belongs to robot.
        CONJURE_REQUIRE_OK(fixture.database->scan());
        CONJURE_REQUIRE_OK(fixture.database->import(std::array{other}, fixture.jobs));
        CHECK(fixture.database->last_import(robot).failure == "source asked to fail");
        CHECK(fixture.database->last_import(robot).attempt == problem.attempt);
        CHECK(fixture.database->last_import(other).failure.empty());

        fixture.write_source("robot.ta", "sub Body\nwarn repaired\nrobot");
        CONJURE_REQUIRE_OK(fixture.database->import(std::array{robot}, fixture.jobs));
        CHECK(fixture.database->last_import(robot).failure.empty());
        CHECK(fixture.database->last_import(body).warnings == std::vector<std::string>{"repaired"});
        CHECK(problem.failure == "source asked to fail");

        asset_database reopened(*fixture.fileSystem, fixture.importers, fixture.manager->types(), &fixture.jobs);
        CONJURE_REQUIRE_OK(reopened.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(reopened.add_mount("engine", "engine"));
        CONJURE_REQUIRE_OK(reopened.open(".conjure/cache", "test"));
        CHECK(reopened.contains(robot));
        CHECK(reopened.last_import(robot).warnings.empty());

        fixture.write_source("robot.ta", "sub Body\nrobot");
        CONJURE_REQUIRE_OK(fixture.database->import(std::array{robot}, fixture.jobs));
        CHECK(fixture.database->last_import(body).warnings.empty());
        CHECK(fixture.database->last_import(body).attempt > problem.attempt);
    }

    TEST_CASE("asset_database - a cache failure keeps the reason alongside the importer's warnings") {
        pipeline_fixture fixture(PROBED_DATABASE);
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        fixture.write_source("bad.ta", "warn light missing\nbad");
        fixture.probe.fail_call(probe_file_system::operation::WRITE_FILE, ".cab.tmp", 1);
        fixture.scan_and_import();
        const asset_id id = fixture.id_of("bad.ta");
        const import_diagnostics problem = fixture.database->last_import(id);
        CHECK(problem.failure.find("nothing was replaced") != std::string::npos);
        CHECK(problem.warnings == std::vector<std::string>{"light missing"});
        fixture.probe.clear_failures();
        fixture.write_source("bad.ta", "good");
        CONJURE_REQUIRE_OK(fixture.database->import(std::array{id}, fixture.jobs));
        CHECK(fixture.database->last_import(id).failure.empty());
        CHECK(fixture.database->last_import(id).warnings.empty());
    }

    TEST_CASE("asset_database - the snapshot round-trips the in-memory records") {
        pipeline_fixture fixture = {};
        fixture.write_source("leaf.ta", "leaf");
        fixture.write_source("top.ta", "dep-path leaf.ta\nsub Part\ntop");
        fixture.scan_and_import();
        const std::vector<asset_record> before = fixture.database->records();
        CHECK(fixture.fileSystem->exists(".conjure/cache/db.bin"));

        asset_database reopened(*fixture.fileSystem, fixture.importers, fixture.manager->types(), &fixture.jobs);
        CONJURE_REQUIRE_OK(reopened.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(reopened.add_mount("engine", "engine"));
        CONJURE_REQUIRE_OK(reopened.open(".conjure/cache", "test"));
        std::vector<asset_record> after = reopened.records();
        REQUIRE(after.size() == before.size());
        for (const asset_record &record : before) {
            CAPTURE(record.relativePath);
            const std::optional<asset_record> loaded = reopened.find(record.id);
            REQUIRE(loaded.has_value());
            CHECK(loaded->parentId == record.parentId);
            CHECK(loaded->type == record.type);
            CHECK(loaded->relativePath == record.relativePath);
            CHECK(loaded->subPath == record.subPath);
            CHECK(loaded->importerId == record.importerId);
            CHECK(loaded->displayName == record.displayName);
            CHECK(loaded->sourceHash == record.sourceHash);
            CHECK(loaded->settingsHash == record.settingsHash);
            CHECK(loaded->payloadHash == record.payloadHash);
            CHECK(loaded->status == record.status);
            CHECK(reopened.dependencies_of(record.id) == fixture.database->dependencies_of(record.id));
        }
        CHECK(reopened.stale_ids().empty());

        // A rescan after the snapshot hashes nothing: size and write time match.
        core::result<scan_report> rescan = reopened.scan();
        CONJURE_REQUIRE_OK(rescan);
        CHECK(rescan.value().hashed == 0);
        CHECK(rescan.value().recordsAdded == 0);
    }

    TEST_CASE("asset_database - a snapshot for other mounts or a corrupt snapshot is ignored") {
        pipeline_fixture fixture = {};
        fixture.write_source("a.ta", "A");
        fixture.scan_and_import();

        conjure::testing::log_capture logs = {};
        asset_database otherMounts(*fixture.fileSystem, fixture.importers, fixture.manager->types());
        CONJURE_REQUIRE_OK(otherMounts.add_mount("content", "assets"));
        CONJURE_REQUIRE_OK(otherMounts.open(".conjure/cache", "test"));
        CHECK(otherMounts.record_count() == 0);
        CHECK(logs.contains(core::log_level::INFO, "snapshot not used"));

        CONJURE_REQUIRE_OK(fixture.fileSystem->write_file(".conjure/cache/db.bin", bytes_of("garbage")));
        asset_database corrupt(*fixture.fileSystem, fixture.importers, fixture.manager->types());
        CONJURE_REQUIRE_OK(corrupt.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(corrupt.add_mount("engine", "engine"));
        CONJURE_REQUIRE_OK(corrupt.open(".conjure/cache", "test"));
        CHECK(corrupt.record_count() == 0);
        CONJURE_REQUIRE_OK(corrupt.scan());
        CHECK(corrupt.record_count() == 1);
    }

    TEST_CASE("asset_database - a snapshot written before a mount was added after the others is used") {
        // An engine that mounts one folder more must not import every project again at its first start.
        pipeline_fixture fixture = {};
        fixture.write_source("a.ta", "A");
        fixture.write_source("b.ta", "dep-path a.ta\nB");
        fixture.scan_and_import();
        core::vfs::memory_file_system added = {};
        CONJURE_REQUIRE_OK(added.write_file("alpha/new.ta", bytes_of("new")));

        conjure::testing::log_capture logs = {};
        std::vector<std::string> mounts = {"assets", "engine"};
        bool used = true;
        SUBCASE("added last") {
            mounts.emplace_back("added");
        }
        SUBCASE("added between them") {
            mounts.insert(mounts.begin() + 1, "added");
            used = false;
        }
        SUBCASE("one is gone") {
            mounts.pop_back();
            used = false;
        }
        asset_database reopened(*fixture.fileSystem, fixture.importers, fixture.manager->types(), &fixture.jobs);
        for (const std::string &name : mounts) {
            if (name == "added") {
                CONJURE_REQUIRE_OK(reopened.add_mount(name, "", added, false));
            } else {
                CONJURE_REQUIRE_OK(reopened.add_mount(name, name));
            }
        }
        CONJURE_REQUIRE_OK(reopened.open(".conjure/cache", "test"));
        CHECK(reopened.record_count() == (used ? 2 : 0));
        CHECK(logs.contains(core::log_level::INFO, "snapshot not used") != used);
        if (used) {
            CHECK(reopened.stale_ids().empty());
            const core::result<scan_report> scanned = reopened.scan();
            CONJURE_REQUIRE_OK(scanned);
            CHECK(scanned.value().recordsAdded == 1);
            CHECK(scanned.value().hashed == 1);
            const std::optional<asset_id> found = reopened.find_by_path("added://alpha/new.ta");
            REQUIRE(found.has_value());
            CHECK(reopened.stale_ids() == std::vector<asset_id>{*found});
        }
    }

    TEST_CASE("asset_database - a snapshot of the format before is read, a later or a cut one is not") {
        pipeline_fixture fixture = {};
        fixture.write_source("a.ta", "A");
        fixture.scan_and_import();
        const asset_id a = fixture.id_of("a.ta");
        core::result<std::vector<std::byte>> saved = fixture.fileSystem->read_file(".conjure/cache/db.bin");
        CONJURE_REQUIRE_OK(saved);
        std::vector<std::byte> bytes = std::move(saved).value();
        REQUIRE(bytes[4] == std::byte{2});   // the format version, after "CJDB"

        bool used = false;
        SUBCASE("version 1, which ends before the list of taken uuids") {
            bytes[4] = std::byte{1};
            bytes.resize(bytes.size() - 4);   // the list's count: it is empty here
            used = true;
        }
        SUBCASE("a later version") {
            bytes[4] = std::byte{3};
        }
        SUBCASE("cut inside the list of taken uuids") {
            bytes.pop_back();
        }
        CONJURE_REQUIRE_OK(fixture.fileSystem->write_file(".conjure/cache/db.bin", bytes));
        conjure::testing::log_capture logs = {};
        asset_database reopened(*fixture.fileSystem, fixture.importers, fixture.manager->types(), &fixture.jobs);
        CONJURE_REQUIRE_OK(reopened.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(reopened.add_mount("engine", "engine"));
        CONJURE_REQUIRE_OK(reopened.open(".conjure/cache", "test"));
        CHECK(reopened.record_count() == (used ? 1 : 0));
        CHECK(logs.contains(core::log_level::INFO, "snapshot not used") != used);
        core::result<scan_report> report = reopened.scan();
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().stale.empty() == used);
        CHECK(reopened.find_by_path("assets://a.ta") == std::optional<asset_id>(a));
    }

    TEST_CASE("asset_database - a crash after an import and before the next save keeps no old dependency list") {
        pipeline_fixture fixture = {};
        fixture.write_source("first.ta", "first");
        fixture.write_source("second.ta", "second");
        fixture.write_source("scene.ta", "dep-path first.ta\nscene");
        fixture.scan_and_import();
        const asset_id scene = fixture.id_of("scene.ta");
        const asset_id second = fixture.id_of("second.ta");

        usize expected = 2;
        SUBCASE("it uses another asset, and as many as before") {
            fixture.write_source("scene.ta", "dep-path second.ta\nscene, edited");
            expected = 1;
        }
        SUBCASE("the cached file has other content now") {
            fixture.write_source("scene.ta", "dep-path first.ta\ndep-path second.ta\nscene, edited");
        }
        SUBCASE("only what it depends on is new") {
            fixture.write_source("scene.ta", "dep-path first.ta\ndep-path second.ta\nscene");
        }
        // The scan saves the new source's hash with the old dependencies. What the import saves is lost.
        constexpr std::string_view SNAPSHOT = ".conjure/cache/db.bin";
        CONJURE_REQUIRE_OK(fixture.database->scan());
        const std::vector<std::byte> saved = fixture.fileSystem->read_file(SNAPSHOT).value();
        CONJURE_REQUIRE_OK(fixture.database->import_stale(fixture.jobs));
        REQUIRE(fixture.database->dependencies_of(scene).size() == expected);
        CONJURE_REQUIRE_OK(fixture.fileSystem->write_file(SNAPSHOT, saved));

        asset_database restarted(*fixture.fileSystem, fixture.importers, fixture.manager->types(), &fixture.jobs);
        CONJURE_REQUIRE_OK(restarted.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(restarted.add_mount("engine", "engine"));
        CONJURE_REQUIRE_OK(restarted.open(".conjure/cache", "test"));
        CONJURE_REQUIRE_OK(restarted.scan());
        CHECK(restarted.stale_ids() == std::vector<asset_id>{scene});
        CONJURE_REQUIRE_OK(restarted.import_stale(fixture.jobs));
        const std::vector<asset_id> used = restarted.dependencies_of(scene);
        CHECK(used.size() == expected);
        CHECK(std::find(used.begin(), used.end(), second) != used.end());
        CHECK(restarted.stale_ids().empty());
    }

    TEST_CASE("asset_database - what is remembered of a taken uuid is saved, bounded, and ends with the uuid") {
        pipeline_fixture fixture = {};
        fixture.write_source("a.ta", "A");
        fixture.write_source("b.ta", "B");
        fixture.scan_and_import();
        const asset_id a = fixture.id_of("a.ta");
        const asset_id b = fixture.id_of("b.ta");
        fixture.database->remember_taken_uuid(b, "assets://before/b.ta");
        for (u32 number = 0; number < 12; ++number) {
            fixture.database->remember_taken_uuid(a, std::format("assets://before/{}.ta", number));
        }
        asset_database reopened(*fixture.fileSystem, fixture.importers, fixture.manager->types(), &fixture.jobs);
        CONJURE_REQUIRE_OK(reopened.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(reopened.add_mount("engine", "engine"));
        CONJURE_REQUIRE_OK(reopened.open(".conjure/cache", "test"));
        CONJURE_REQUIRE_OK(reopened.scan());
        for (u32 number = 0; number < 12; ++number) {
            CAPTURE(number);
            CHECK(reopened.was_uuid_taken_from(a, std::format("assets://before/{}.ta", number)) == (number >= 4));
        }
        CHECK(reopened.was_uuid_taken_from(b, "assets://before/b.ta"));
        CHECK_FALSE(reopened.was_uuid_taken_from(b, "assets://before/11.ta"));

        // Deleted in the editor: undoing that brings the asset back as it was. The next scan ends it.
        CONJURE_REQUIRE_OK(reopened.delete_asset(b));
        CHECK(reopened.was_uuid_taken_from(b, "assets://before/b.ta"));
        CONJURE_REQUIRE_OK(reopened.scan());
        CHECK_FALSE(reopened.was_uuid_taken_from(b, "assets://before/b.ta"));
        CHECK(reopened.was_uuid_taken_from(a, "assets://before/11.ta"));

        // The asset is moved in the editor: no old path of it takes the uuid any more.
        CONJURE_REQUIRE_OK(reopened.move_asset(a, "assets://elsewhere/a.ta"));
        for (u32 number = 0; number < 12; ++number) {
            CHECK_FALSE(reopened.was_uuid_taken_from(a, std::format("assets://before/{}.ta", number)));
        }
    }

    TEST_CASE("regression - code sweep F734 deleting many assets rebuilds and saves once") {
        using operation = probe_file_system::operation;
        pipeline_fixture fixture(PROBED_DATABASE);
        constexpr usize COUNT = 32;
        for (usize index = 0; index < COUNT; ++index) {
            CAPTURE(index);
            fixture.write_source(std::format("props/{}.ta", index), "sub Part\nbase");
        }
        fixture.write_source("keep.ta", "kept");
        fixture.scan_and_import();
        const asset_id kept = fixture.id_of("keep.ta");
        std::vector<asset_id> primaries = {};
        std::vector<asset_id> children = {};
        for (usize index = 0; index < COUNT; ++index) {
            CAPTURE(index);
            primaries.push_back(fixture.id_of(std::format("props/{}.ta", index)));
            children.push_back(fixture.id_of(std::format("props/{}.ta#Part", index)));
        }
        const u64 revision = fixture.database->revision();
        fixture.probe.reset_counts();
        CONJURE_REQUIRE_OK(fixture.database->delete_assets(primaries));
        CHECK(fixture.database->revision() == revision + 1);
        CHECK(fixture.probe.count(operation::WRITE_FILE_ATOMIC, "db.bin") == 1);
        CHECK(fixture.database->record_count() == 1);
        CHECK(fixture.database->find_by_path("assets://keep.ta") == kept);
        CHECK(fixture.cache().contains(kept));
        for (usize index = 0; index < COUNT; ++index) {
            CAPTURE(index);
            const std::string path = std::format("assets/props/{}.ta", index);
            CHECK_FALSE(fixture.fileSystem->exists(path));
            CHECK_FALSE(fixture.fileSystem->exists(meta_path_of(path)));
            CHECK_FALSE(fixture.cache().contains(primaries[index]));
            CHECK_FALSE(fixture.cache().contains(children[index]));
        }
    }

    TEST_CASE("regression - code sweep F734 a refused batch leaves even its first asset untouched") {
        using operation = probe_file_system::operation;
        pipeline_fixture fixture(PROBED_DATABASE);
        fixture.write_source("one.ta", std::string(32 * 1024, 'x'));
        fixture.write_source("two.ta", "sub Part\nsecond");
        fixture.scan_and_import();
        std::vector<asset_id> primaries = {fixture.id_of("one.ta"), fixture.id_of("two.ta")};
        const auto before = file_contents(*fixture.fileSystem);
        const u64 revision = fixture.database->revision();
        fixture.probe.reset_counts();
        SUBCASE("the last id is unknown") {
            primaries.push_back(test_id(912));
        }
        SUBCASE("the last id is a sub-asset") {
            primaries.push_back(fixture.id_of("two.ta#Part"));
        }
        SUBCASE("the first id occurs twice") {
            primaries.push_back(primaries.front());
        }
        SUBCASE("empty selection") {
            primaries.clear();
        }
        SUBCASE("the last file cannot be opened for rollback") {
            fixture.probe.fail_call(operation::OPEN_READ, "", 4);
        }
        SUBCASE("the last file cannot be staged") {
            fixture.probe.fail_call(operation::RENAME, "", 4);
        }
        SUBCASE("the last file cannot be removed") {
            fixture.probe.fail_call(operation::REMOVE, "", 4);
        }
        SUBCASE("reinstating the first source also fails once") {
            fixture.probe.fail_call(operation::REMOVE, "", 4);
            fixture.probe.fail_call(operation::WRITE_FILE_ATOMIC, "", 2);
        }
        const auto refused = fixture.database->delete_assets(primaries);
        CHECK_FALSE(refused.has_value());
        CHECK(fixture.database->revision() == revision);
        CHECK(fixture.probe.count(operation::WRITE_FILE_ATOMIC, "db.bin") == 0);
        CHECK(fixture.database->record_count() == 3);
        CHECK(file_contents(*fixture.fileSystem) == before);
    }

    TEST_CASE("asset_database - waiting families release a folder only after a successful move") {
        const conjure::testing::temp_directory project("folder_waiting");
        core::vfs::native_file_system files(project.path());
        pipeline_fixture fixture(files);
        auto &database = *fixture.database;
        CONJURE_REQUIRE_OK(project.write_text("assets/box/a.ta", "sub Body\nrobot"));
        fixture.scan_and_import();
        const auto original = fixture.id_of("box/a.ta");
        const auto part = database.find_by_path("assets://box/a.ta#Body");
        REQUIRE(part.has_value());
        const auto saved = database.capture_folder("assets://box");
        CONJURE_REQUIRE_OK(saved);
        const auto take = [&]() {
            return core::vfs::move_native_entry_below(project.path(), "assets/box", "slot");
        };
        CONJURE_REQUIRE_OK(database.move_folder(saved.value(), false, take));
        CONJURE_REQUIRE_OK(project.write_text("assets/box/a.ta", "sub Body\nother"));
        fixture.scan_and_import();
        const auto waiting = fixture.id_of("box/a.ta");
        REQUIRE(waiting != original);
        const auto child = database.find_by_path("assets://box/a.ta#Body");
        REQUIRE(child.has_value());
        REQUIRE(std::filesystem::remove(project.file("assets/box/a.ta")));
        REQUIRE(std::filesystem::remove(project.file("assets/box/a.ta.meta")));
        REQUIRE(std::filesystem::remove(project.file("assets/box")));
        CONJURE_REQUIRE_OK(database.mark_source_missing(waiting));
        const auto refuse = []() -> core::result<void> {
            return core::error(core::error_code::IO_FAILURE, "held");
        };
        CONJURE_CHECK_ERROR(database.move_folder(*saved, true, refuse), core::error_code::IO_FAILURE);
        CHECK(database.contains(waiting));
        CHECK(database.contains(*child));
        CONJURE_REQUIRE_OK(database.move_folder(*saved, true, [&]() {
            return core::vfs::move_native_entry_below(project.path(), "slot", "assets/box");
        }));
        CHECK_FALSE(database.contains(waiting));
        CHECK_FALSE(database.contains(*child));
        CHECK(database.find_by_path("assets://box/a.ta") == original);
        CHECK(database.find_by_path("assets://box/a.ta#Body") == part);

        CONJURE_REQUIRE_OK(project.write_text("assets/box/late.ta", "late"));
        const auto late = database.add_file("assets://box/late.ta");
        CONJURE_REQUIRE_OK(late);
        REQUIRE(std::filesystem::remove(project.file("assets/box/late.ta")));
        REQUIRE(std::filesystem::remove(project.file("assets/box/late.ta.meta")));
        CONJURE_REQUIRE_OK(database.mark_source_missing(*late));
        CONJURE_REQUIRE_OK(database.move_folder(*saved, false, take));
        CHECK_FALSE(database.contains(original));
        CHECK_FALSE(database.contains(*part));
    }

    TEST_CASE("asset_database - copied sources wait in order and only a successful grouped removal drops them") {
        const conjure::testing::temp_directory project("waiting_copies");
        core::vfs::native_file_system files(project.path());
        pipeline_fixture fixture(files);
        auto &database = *fixture.database;
        CONJURE_REQUIRE_OK(project.write_text("assets/copies/a.ta", "first"));
        CONJURE_REQUIRE_OK(project.write_text("assets/copies/b.ta", "second"));
        CONJURE_REQUIRE_OK(project.write_text("assets/other.ta", "not a copy"));
        const auto a = database.add_file("assets://copies/a.ta");
        const auto b = database.add_file("assets://copies/b.ta");
        const auto other = database.add_file("assets://other.ta");
        CONJURE_REQUIRE_OK(a);
        CONJURE_REQUIRE_OK(b);
        CONJURE_REQUIRE_OK(other);
        const auto copies = database.capture_folder("assets://copies");
        const auto outside = database.capture_folder("assets://other.ta");
        CONJURE_REQUIRE_OK(copies);
        CONJURE_REQUIRE_OK(outside);
        const assets::asset_id order[] = {*b, *a};
        database.defer_copies(order, *a);
        CHECK_FALSE(database.is_import_deferred(*other));
        const auto batch = database.next_deferred({.sources = 10});
        REQUIRE(batch.size() == 1);
        CHECK(batch.front() == *b);
        const assets::asset_database::folder_records *const target[] = {&copies.value()};
        const assets::asset_database::folder_records *const wrong[] = {&outside.value()};
        const auto move = []() { return core::status::success(); };
        const auto blocked = []() -> core::result<void> {
            return core::error(core::error_code::IO_FAILURE, "held");
        };
        CONJURE_CHECK_ERROR(database.move_folders(wrong, false, move, true), core::error_code::INVALID_STATE);
        CONJURE_CHECK_ERROR(database.move_folders(target, false, move), core::error_code::INVALID_STATE);
        CONJURE_CHECK_ERROR(database.move_folders(target, false, blocked, true), core::error_code::IO_FAILURE);
        CHECK(database.deferred_imports().remaining == 2);
        CHECK(database.contains(*other));
        CONJURE_REQUIRE_OK(database.move_folders(target, false, move, true));
        CHECK(database.deferred_imports().remaining == 0);
        CHECK_FALSE(database.contains(*a));
        CHECK_FALSE(database.contains(*b));
    }

    TEST_CASE("asset_database - several trees leave and come back in one step, or none of them does") {
        const conjure::testing::temp_directory project("several_trees");
        core::vfs::native_file_system files(project.path());
        pipeline_fixture fixture(files);
        auto &database = *fixture.database;
        CONJURE_REQUIRE_OK(project.write_text("assets/a.ta", "sub Body\nrobot"));
        CONJURE_REQUIRE_OK(project.write_text("assets/box/b.ta", "sub Body\ncrate"));
        CONJURE_REQUIRE_OK(project.write_text("assets/box/keep.ta", "keep"));
        fixture.scan_and_import();
        const auto first = fixture.id_of("a.ta");
        const auto second = fixture.id_of("box/b.ta");
        const auto kept = fixture.id_of("box/keep.ta");
        const auto part = database.find_by_path("assets://box/b.ta#Body");
        REQUIRE(part.has_value());
        const auto a = database.capture_folder("assets://a.ta");
        const auto b = database.capture_folder("assets://box/b.ta");
        const auto box = database.capture_folder("assets://box");
        CONJURE_REQUIRE_OK(a);
        CONJURE_REQUIRE_OK(b);
        CONJURE_REQUIRE_OK(box);
        const assets::asset_database::folder_records *const both[] = {&a.value(), &b.value()};
        const assets::asset_database::folder_records *const nested[] = {&b.value(), &box.value()};
        const assets::asset_database::folder_records *const twice[] = {&a.value(), &a.value()};
        usize moves = 0;
        const auto move = [&]() {
            ++moves;
            return core::status::success();
        };

        CONJURE_CHECK_ERROR(database.move_folders(nested, false, move), core::error_code::INVALID_ARGUMENT);
        CONJURE_CHECK_ERROR(database.move_folders(twice, false, move), core::error_code::INVALID_ARGUMENT);
        CHECK(moves == 0);
        const auto refuse = []() -> core::result<void> {
            return core::error(core::error_code::IO_FAILURE, "held");
        };
        CONJURE_CHECK_ERROR(database.move_folders(both, false, refuse), core::error_code::IO_FAILURE);
        CHECK(database.contains(first));
        CHECK(database.contains(second));

        CONJURE_REQUIRE_OK(database.move_folders(both, false, move));
        CHECK(moves == 1);
        CHECK_FALSE(database.contains(first));
        CHECK_FALSE(database.contains(second));
        CHECK_FALSE(database.contains(*part));
        CHECK(database.contains(kept));
        // The second tree is gone from the database already, so the first one stays out of it too.
        CONJURE_CHECK_ERROR(database.move_folders(both, false, move), core::error_code::INVALID_STATE);

        CONJURE_REQUIRE_OK(database.move_folder(b.value(), true, move));
        CONJURE_CHECK_ERROR(database.move_folders(both, true, move), core::error_code::ALREADY_EXISTS);
        CHECK_FALSE(database.contains(first));
        CONJURE_REQUIRE_OK(database.move_folder(b.value(), false, move));
        CONJURE_REQUIRE_OK(database.move_folders(both, true, move));
        CHECK(database.find_by_path("assets://a.ta") == first);
        CHECK(database.find_by_path("assets://box/b.ta") == second);
        CHECK(database.find_by_path("assets://box/b.ta#Body") == part);
        CHECK(moves == 4);
    }

    TEST_CASE("asset_database - a folder move keeps the cooked family and restores its users in one edit") {
        const conjure::testing::temp_directory project("database_folder");
        core::vfs::native_file_system files(project.path());
        pipeline_fixture fixture(files);
        auto &database = *fixture.database;
        CONJURE_REQUIRE_OK(project.write_text("assets/prop/model.ta", "sub Body\nrobot"));
        CONJURE_REQUIRE_OK(project.write_text("assets/props/outside.ta", "unrelated"));
        fixture.scan_and_import();
        const auto model = fixture.id_of("prop/model.ta");
        const auto part = database.find_by_path("assets://prop/model.ta#Body");
        REQUIRE(part.has_value());
        CONJURE_REQUIRE_OK(project.write_text("assets/user.ta", std::format("dep {}\nuses it", model)));
        fixture.scan_and_import();
        const auto user = fixture.id_of("user.ta");
        REQUIRE(database.dependents_of(model) == std::vector<asset_id>{user});
        const auto saved = database.capture_folder("assets://prop");
        CONJURE_REQUIRE_OK(saved);
        CHECK(saved.value().memory() > 0);
        const auto revision = database.revision();
        const auto refuse = []() -> core::result<void> {
            return core::error(core::error_code::IO_FAILURE, "busy");
        };
        CONJURE_CHECK_ERROR(database.move_folder(saved.value(), false, refuse), core::error_code::IO_FAILURE);
        CHECK(database.revision() == revision);
        CHECK(database.contains(model));
        const auto take = [&]() {
            return core::vfs::move_native_entry_below(project.path(), "assets/prop", "slot");
        };
        const auto restore = [&]() {
            return core::vfs::move_native_entry_below(project.path(), "slot", "assets/prop");
        };
        CONJURE_REQUIRE_OK(database.move_folder(saved.value(), false, take));
        CHECK(database.revision() == revision + 1);
        CHECK_FALSE(database.contains(model));
        CHECK_FALSE(database.contains(*part));
        CHECK(database.find_by_path("assets://props/outside.ta").has_value());
        CONJURE_REQUIRE_OK(fixture.cache().read(*part));
        SUBCASE("another source took the id before undo") {
            CONJURE_REQUIRE_OK(project.write_text("assets/copy.ta", "copy"));
            const auto bytes = files.read_file("slot/model.ta.meta");
            CONJURE_REQUIRE_OK(bytes);
            CONJURE_REQUIRE_OK(files.write_file("assets/copy.ta.meta", bytes.value()));
            CONJURE_REQUIRE_OK(database.add_file("assets://copy.ta"));
            CHECK_FALSE(database.move_folder(saved.value(), true, restore).has_value());
            CHECK(database.find_by_path("assets://copy.ta") == model);
            CHECK(files.exists("slot/model.ta"));
            CHECK_FALSE(files.exists("assets/prop"));
        }
        SUBCASE("undo and redo") {
            CONJURE_REQUIRE_OK(database.move_folder(saved.value(), true, restore));
            CHECK(database.revision() == revision + 2);
            CHECK(database.find_by_path("assets://prop/model.ta") == model);
            CHECK(database.find_by_path("assets://prop/model.ta#Body") == part);
            CHECK(database.dependents_of(model) == std::vector<asset_id>{user});
            CHECK_FALSE(database.is_stale(model));
            CONJURE_REQUIRE_OK(database.move_folder(saved.value(), false, take));
            CHECK_FALSE(database.contains(*part));
        }
    }

    TEST_CASE("asset_database - permanent removal stages a whole folder beside it and refuses an occupied route") {
        const conjure::testing::temp_directory project("database_discard");
        core::vfs::native_file_system files(project.path());
        CONJURE_REQUIRE_OK(project.write_text("assets/sub/tree/model.ta", "model"));
        pipeline_fixture fixture(files);
        fixture.scan_and_import();
        auto &database = *fixture.database;
        const auto id = fixture.id_of("sub/tree/model.ta");
        CHECK_FALSE(database.capture_folder("assets://").has_value());
        CHECK_FALSE(database.capture_folder("assets://sub/../tree").has_value());
        const auto saved = database.capture_folder("assets://sub/tree");
        CONJURE_REQUIRE_OK(saved);
        CONJURE_REQUIRE_OK(database.discard_folder(saved.value()));
        CHECK_FALSE(database.contains(id));
        CHECK_FALSE(files.exists("assets/sub/tree"));
        const auto left = core::vfs::list_native_directory(project.file("assets/sub"));
        CONJURE_REQUIRE_OK(left);
        CHECK(left.value().empty());
        CHECK_FALSE(database.discard_folder(saved.value()).has_value());
    }

    TEST_CASE("asset_database - permanent deletion clears read-only entries and all removed cooked parts") {
        const conjure::testing::temp_directory project("database_read_only");
        core::vfs::native_file_system files(project.path());
        CONJURE_REQUIRE_OK(project.write_text("assets/prop/inside/model.ta", "sub Body\nrobot"));
        CONJURE_REQUIRE_OK(project.write_text("assets/keep.ta", "kept"));
        pipeline_fixture fixture(files);
        fixture.scan_and_import();
        auto &database = *fixture.database;
        const auto model = fixture.id_of("prop/inside/model.ta");
        const auto part = database.find_by_path("assets://prop/inside/model.ta#Body");
        REQUIRE(part.has_value());
        const auto keep = fixture.id_of("keep.ta");
        REQUIRE(fixture.cache().contains(model));
        REQUIRE(fixture.cache().contains(*part));
        const auto folder = database.capture_folder("assets://prop");
        CONJURE_REQUIRE_OK(folder);
        const auto inner = project.file("assets/prop/inside");
        std::error_code error = {};
        const auto write = std::filesystem::perms::owner_write | std::filesystem::perms::group_write |
          std::filesystem::perms::others_write;
        std::filesystem::permissions(inner / "model.ta", write, std::filesystem::perm_options::remove, error);
        REQUIRE_FALSE(error);
        std::filesystem::permissions(inner, write, std::filesystem::perm_options::remove, error);
        REQUIRE_FALSE(error);
        const auto removed = database.discard_folder(folder.value());
        CONJURE_REQUIRE_OK(removed);
        CHECK(removed->empty());
        CHECK_FALSE(fixture.cache().contains(model));
        CHECK_FALSE(fixture.cache().contains(*part));
        CHECK(fixture.cache().contains(keep));
        CHECK_FALSE(files.exists("assets/prop"));
    }

    TEST_CASE("asset_database - a resumed permanent deletion can clear a read-only subtree") {
        const conjure::testing::temp_directory project("database_resume_read_only");
        core::vfs::native_file_system files(project.path());
        const auto name = std::format(".conjure-folder.tmp-delete-{}", asset_id::generate());
        const auto folder = "assets/" + name;
        CONJURE_REQUIRE_OK(project.write_text(folder + "/entry/inside/data", "partial"));
        CONJURE_REQUIRE_OK(project.write_text(folder + "/remove.tmp", name));
        const auto inner = project.file(folder + "/entry/inside");
        std::error_code error = {};
        const auto write = std::filesystem::perms::owner_write | std::filesystem::perms::group_write |
          std::filesystem::perms::others_write;
        std::filesystem::permissions(inner / "data", write, std::filesystem::perm_options::remove, error);
        REQUIRE_FALSE(error);
        std::filesystem::permissions(inner, write, std::filesystem::perm_options::remove, error);
        REQUIRE_FALSE(error);
        pipeline_fixture fixture(files);
        CONJURE_REQUIRE_OK(fixture.database->scan());
        CHECK_FALSE(files.exists(folder));
    }

    TEST_CASE("asset_database - opening finishes only marked permanent folder removals and skips their contents") {
        const conjure::testing::temp_directory project("database_purge");
        core::vfs::native_file_system files(project.path());
        const auto name = std::format(".conjure-folder.tmp-delete-{}", asset_id::generate());
        const auto folder = "assets/sub/" + name;
        const auto other = std::format("assets/.conjure-folder.tmp-delete-{}", asset_id::generate());
        CONJURE_REQUIRE_OK(project.write_text(folder + "/entry/model.ta", "partial"));
        CONJURE_REQUIRE_OK(project.write_text(folder + "/remove.tmp", name));
        CONJURE_REQUIRE_OK(project.write_text(other + "/entry/keep.ta", "outside"));
        CONJURE_REQUIRE_OK(project.write_text(other + "/remove.tmp", std::string(name.size(), 'x')));
        CONJURE_REQUIRE_OK(project.write_text("assets/sub/keep.ta", "original"));
        pipeline_fixture fixture(files);
        CONJURE_REQUIRE_OK(fixture.database->scan());
        CHECK_FALSE(files.exists(folder));
        CHECK(files.exists(other + "/entry/keep.ta"));
        CHECK_FALSE(files.exists(other + "/entry/keep.ta.meta"));
        CHECK(fixture.database->record_count() == 1);
        CHECK(fixture.database->find_by_path("assets://sub/keep.ta").has_value());
        CHECK(is_left_out_of_scan(other + "/entry/keep.ta"));
    }

    TEST_CASE("asset_database - a deleted_source_keeper gets the sources in place of their removal") {
        pipeline_fixture fixture = {};
        fixture.write_source("one.ta", std::string(32 * 1024, 'x'));
        fixture.write_source("two.ta", "sub Part\nsecond");
        fixture.write_source("left.ta", "not wanted");
        fixture.scan_and_import();
        const std::vector<asset_id> primaries = {
          fixture.id_of("one.ta"), fixture.id_of("two.ta"), fixture.id_of("left.ta")
        };
        moving_keeper keeper = {};
        keeper.leaves = primaries[2];
        CONJURE_REQUIRE_OK(fixture.database->delete_assets(primaries, &keeper));
        CHECK(keeper.taken == std::vector<asset_id>{primaries[0], primaries[1]});
        CHECK(fixture.database->record_count() == 0);
        CHECK(fixture.fileSystem->exists("kept/" + primaries[0].to_string()));
        CHECK(fixture.fileSystem->exists("kept/" + primaries[1].to_string()));
        CHECK_FALSE(fixture.fileSystem->exists("kept/" + primaries[2].to_string()));
        for (const std::string_view name : {"one.ta", "two.ta", "left.ta"}) {
            CAPTURE(name);
            CHECK_FALSE(fixture.fileSystem->exists(std::format("assets/{}", name)));
            CHECK_FALSE(fixture.fileSystem->exists(std::format("assets/{}.meta", name)));
        }
    }

    TEST_CASE("regression - #392 a large selection moves sources without keeping every read handle open") {
        pipeline_fixture fixture(PROBED_DATABASE);
        constexpr usize COUNT = 1025;
        const std::string contents(4097, 'x');
        for (usize index = 0; index < COUNT; ++index) {
            fixture.write_source(std::format("{}.ta", index), contents);
        }
        CONJURE_REQUIRE_OK(fixture.database->scan());
        std::vector<asset_id> ids = {};
        for (usize index = 0; index < COUNT; ++index) {
            ids.push_back(fixture.id_of(std::format("{}.ta", index)));
        }
        moving_keeper keeper = {};
        fixture.probe.reset_counts();
        SUBCASE("the sources move into the undo folder") {
            CONJURE_REQUIRE_OK(fixture.database->delete_assets(ids, &keeper));
            CHECK(keeper.taken == ids);
            CHECK(fixture.database->record_count() == 0);
            const auto last = fixture.fileSystem->read_text_file("kept/" + ids.back().to_string());
            CONJURE_REQUIRE_OK(last);
            CHECK(last.value() == contents);
        }
        SUBCASE("a later failure restores both moved sources and an unclaimed source") {
            const auto before = file_contents(*fixture.fileSystem);
            keeper.leaves = ids[256];
            keeper.refuses = ids.back();
            CHECK_FALSE(fixture.database->delete_assets(ids, &keeper).has_value());
            CHECK(keeper.returned.size() == COUNT - 2);
            CHECK(fixture.database->record_count() == COUNT);
            CHECK(file_contents(*fixture.fileSystem) == before);
        }
        SUBCASE("an unclaimed source cannot be opened for rollback under its staged name") {
            const auto before = file_contents(*fixture.fileSystem);
            keeper.leaves = ids[256];
            fixture.probe.fail_call(probe_file_system::operation::OPEN_READ, "256.ta.tmp-delete-", 1);
            CHECK_FALSE(fixture.database->delete_assets(ids, &keeper).has_value());
            CHECK(keeper.returned.size() == 256);
            CHECK(fixture.database->record_count() == COUNT);
            CHECK(file_contents(*fixture.fileSystem) == before);
        }
        // The first 256 retain their original rollback handles. Only one more is needed for preflight.
        CHECK(fixture.probe.peak_reads() == 257);
    }

    TEST_CASE("regression - #392 exhausting rollback handles never requires a sidecar write") {
        using operation = probe_file_system::operation;
        pipeline_fixture fixture(PROBED_DATABASE);
        constexpr usize COUNT = 257;
        const std::string contents(4097, 'x');
        for (usize index = 0; index < COUNT; ++index) {
            fixture.write_source(std::format("{}.ta", index), contents);
        }
        CONJURE_REQUIRE_OK(fixture.database->scan());
        std::vector<asset_id> ids = {};
        for (usize index = 0; index < COUNT; ++index) {
            ids.push_back(fixture.id_of(std::format("{}.ta", index)));
        }
        moving_keeper keeper = {};
        keeper.leaves = ids.back();
        const auto before = file_contents(*fixture.fileSystem);
        const auto revision = fixture.database->revision();
        fixture.probe.reset_counts();
        fixture.probe.fail_call(operation::OPEN_READ, "256.ta.tmp-delete-", 1);
        fixture.probe.fail_call(operation::WRITE_FILE_ATOMIC, "", 1);
        bool unchanged = false;
        const auto refused = fixture.database->delete_assets(ids, &keeper, &unchanged);
        REQUIRE_FALSE(refused.has_value());
        CHECK(refused.get_error().message().find("open for rollback") != std::string::npos);
        CHECK(unchanged);
        CHECK(keeper.returned.size() == COUNT - 1);
        CHECK(fixture.probe.count(operation::REMOVE, "") == 0);
        CHECK(fixture.probe.count(operation::WRITE_FILE_ATOMIC, "") == 0);
        CHECK(fixture.database->revision() == revision);
        CHECK(fixture.database->record_count() == COUNT);
        CHECK(file_contents(*fixture.fileSystem) == before);
    }

    TEST_CASE("asset_database - delete_assets distinguishes an early refusal from a committed deletion") {
        pipeline_fixture fixture(PROBED_DATABASE);
        fixture.write_source("prop.ta", "kept");
        fixture.scan_and_import();
        const auto prop = fixture.id_of("prop.ta");
        const auto before = file_contents(*fixture.fileSystem);
        bool unchanged = false;
        const std::array repeated = {prop, prop};
        CHECK_FALSE(fixture.database->delete_assets(repeated, nullptr, &unchanged).has_value());
        CHECK(unchanged);
        CHECK(file_contents(*fixture.fileSystem) == before);
        CONJURE_REQUIRE_OK(fixture.database->delete_assets(std::span(&prop, 1), nullptr, &unchanged));
        CHECK_FALSE(unchanged);
        CHECK_FALSE(fixture.database->contains(prop));
    }

    TEST_CASE("regression - #392 a refused delete reports whether the sidecar came back") {
        using operation = probe_file_system::operation;
        pipeline_fixture fixture(PROBED_DATABASE);
        fixture.write_source("prop.ta", "kept");
        fixture.scan_and_import();
        const asset_id prop = fixture.id_of("prop.ta");
        const auto before = file_contents(*fixture.fileSystem);
        fixture.probe.reset_counts();
        // Unlink the sidecar, refuse to remove the source, then fail the first recovery write.
        fixture.probe.fail_call(operation::REMOVE, "", 2);
        fixture.probe.fail_call(operation::WRITE_FILE_ATOMIC, "", 1);
        bool restored = true;
        SUBCASE("the second write restores the original bytes") {
            restored = true;
        }
        SUBCASE("the disk stays full") {
            restored = false;
            fixture.probe.before_call(operation::WRITE_FILE_ATOMIC, 2, [&] {
                fixture.probe.fail_call(operation::WRITE_FILE_ATOMIC, "", 1);
            });
        }
        SUBCASE("the restored sidecar cannot take its original name") {
            restored = false;
            fixture.probe.fail_call(operation::RENAME, "", 4);
        }
        bool unchanged = !restored;
        const auto refused = fixture.database->delete_assets(std::span(&prop, 1), nullptr, &unchanged);
        REQUIRE_FALSE(refused.has_value());
        CHECK(unchanged == restored);
        CHECK(fixture.probe.count(operation::WRITE_FILE_ATOMIC, "") == 2);
        CHECK(fixture.database->find_by_path("assets://prop.ta") == prop);
        const auto source = fixture.fileSystem->read_text_file("assets/prop.ta");
        CONJURE_REQUIRE_OK(source);
        CHECK(source.value() == "kept");
        if (restored) {
            CHECK(file_contents(*fixture.fileSystem) == before);
        } else {
            CHECK_FALSE(fixture.fileSystem->exists("assets/prop.ta.meta"));
            CHECK(refused.get_error().message().find("Cannot restore 'assets/prop.ta.meta'") != std::string::npos);
        }
    }

    TEST_CASE("asset_database - a deletion that fails after sources were kept gives them back") {
        using operation = probe_file_system::operation;
        pipeline_fixture fixture(PROBED_DATABASE);
        fixture.write_source("one.ta", std::string(32 * 1024, 'x'));
        fixture.write_source("two.ta", "sub Part\nsecond");
        fixture.scan_and_import();
        const std::vector<asset_id> primaries = {fixture.id_of("one.ta"), fixture.id_of("two.ta")};
        const auto before = file_contents(*fixture.fileSystem);
        fixture.probe.reset_counts();
        moving_keeper keeper = {};
        std::vector<asset_id> expected = {};
        SUBCASE("the keeper refuses the second source") {
            keeper.refuses = primaries[1];
            expected = {primaries[0]};
        }
        SUBCASE("the second .meta cannot be removed") {
            fixture.probe.fail_call(operation::REMOVE, "", 2);
            expected = {primaries[1], primaries[0]};
        }
        CHECK_FALSE(fixture.database->delete_assets(primaries, &keeper).has_value());
        CHECK(keeper.returned == expected);
        CHECK(fixture.database->record_count() == 3);
        CHECK(file_contents(*fixture.fileSystem) == before);
    }

    TEST_CASE("asset_database - set_aside_name names a free file beside it that no scan takes for a source") {
        pipeline_fixture fixture = {};
        fixture.write_source("one.ta", "one");
        fixture.scan_and_import();
        const core::result<std::string> name = set_aside_name(*fixture.fileSystem, "assets/one.ta");
        CONJURE_REQUIRE_OK(name);
        CHECK(name.value().starts_with("assets/one.ta"));
        CHECK_FALSE(fixture.fileSystem->exists(name.value()));
        CONJURE_REQUIRE_OK(fixture.fileSystem->rename("assets/one.ta", name.value()));
        CONJURE_REQUIRE_OK(fixture.database->scan());
        CHECK(fixture.database->record_count() == 1);
        CHECK(fixture.database->records().front().status == asset_record_status::MISSING_SOURCE);
    }

    TEST_CASE("asset_database - add_file, create_asset and delete_asset") {
        pipeline_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.database->scan());
        fixture.write_source("late.ta", "late");
        CONJURE_CHECK_ERROR(fixture.database->add_file("assets://missing.ta"), assets_error::NOT_FOUND);
        CONJURE_CHECK_ERROR(fixture.database->add_file("bogus"), core::error_code::INVALID_ARGUMENT);
        CONJURE_CHECK_ERROR(fixture.database->add_file("other://late.ta"), assets_error::NOT_FOUND);
        core::result<asset_id> added = fixture.database->add_file("assets://late.ta");
        CONJURE_REQUIRE_OK(added);
        CHECK(fixture.id_of("late.ta") == added.value());
        CHECK(fixture.fileSystem->exists("assets/late.ta.meta"));
        CHECK(fixture.database->stale_ids() == std::vector<asset_id>{added.value()});
        CONJURE_CHECK_ERROR(fixture.database->add_file("assets://late.ta"), core::error_code::ALREADY_EXISTS);

        core::result<asset_id> created = fixture.database->create_asset(
          "assets://made/new.ta",
          "conjure.test.text",
          bytes_of("made")
        );
        CONJURE_REQUIRE_OK(created);
        CHECK(fixture.fileSystem->exists("assets/made/new.ta"));
        CHECK(fixture.database->find(created.value())->importerId == "conjure.test.text");
        CONJURE_CHECK_ERROR(
          fixture.database->create_asset("assets://made/new.ta", "conjure.test.text", {}),
          core::error_code::ALREADY_EXISTS
        );
        CONJURE_CHECK_ERROR(
          fixture.database->create_asset("assets://made/x.ta", "conjure.test.nope", {}),
          assets_error::NO_IMPORTER
        );
        CONJURE_REQUIRE_OK(fixture.database->import_stale(fixture.jobs));
        CHECK(fixture.cache().contains(created.value()));

        CONJURE_REQUIRE_OK(fixture.database->delete_asset(created.value()));
        CHECK_FALSE(fixture.fileSystem->exists("assets/made/new.ta"));
        CHECK_FALSE(fixture.fileSystem->exists("assets/made/new.ta.meta"));
        CHECK_FALSE(fixture.cache().contains(created.value()));
        CHECK_FALSE(fixture.database->find(created.value()).has_value());
        CONJURE_CHECK_ERROR(fixture.database->delete_asset(created.value()), assets_error::NOT_FOUND);
    }

    TEST_CASE("regression - a failed asset delete keeps the source, sidecar, records and cache") {
        using operation = probe_file_system::operation;
        pipeline_fixture fixture(PROBED_DATABASE);
        fixture.write_source("prop.ta", "sub Part\nbase");
        fixture.scan_and_import();
        const asset_id prop = fixture.id_of("prop.ta");
        const asset_id part = fixture.id_of("prop.ta#Part");
        SUBCASE("the last file cannot be opened for rollback") {
            fixture.probe.fail_call(operation::OPEN_READ, "", 2);
        }
        SUBCASE("the second rename fails") {
            fixture.probe.fail_call(operation::RENAME, "", 2);
        }
        SUBCASE("the first remove fails") {
            fixture.probe.fail_call(operation::REMOVE, "", 1);
        }
        SUBCASE("the second remove fails") {
            fixture.probe.fail_call(operation::REMOVE, "", 2);
        }
        SUBCASE("the sidecar path is a directory") {
            CONJURE_REQUIRE_OK(fixture.fileSystem->remove("assets/prop.ta.meta"));
            CONJURE_REQUIRE_OK(fixture.fileSystem->create_directories("assets/prop.ta.meta"));
        }
        const auto before = file_contents(*fixture.fileSystem);
        const u64 revision = fixture.database->revision();
        CONJURE_CHECK_ERROR(fixture.database->delete_asset(prop), assets_error::IO_ERROR);
        CHECK(fixture.database->revision() == revision);
        CHECK(fixture.database->find_by_path("assets://prop.ta") == prop);
        CHECK(fixture.database->find_by_path("assets://prop.ta#Part") == part);
        CHECK(file_contents(*fixture.fileSystem) == before);
        CHECK(fixture.fileSystem->exists("assets/prop.ta.meta"));
    }

    TEST_CASE("regression - a source replaced between delete preflight and staging survives") {
        using operation = probe_file_system::operation;
        pipeline_fixture fixture(PROBED_DATABASE);
        fixture.write_source("prop.ta", "old");
        fixture.scan_and_import();
        const asset_id id = fixture.id_of("prop.ta");
        const u64 revision = fixture.database->revision();
        auto expected = file_contents(*fixture.fileSystem);
        for (auto &[path, bytes] : expected) {
            if (path == "assets/prop.ta") {
                bytes = "replacement";
            }
        }
        // The sidecar has moved. Another program replaces the source just before its rename.
        fixture.probe.reset_counts();
        fixture.probe.before_call(operation::RENAME, 2, [&] {
            fixture.write_source("prop.ta", "replacement");
        });
        const auto refused = fixture.database->delete_asset(id);
        REQUIRE_FALSE(refused.has_value());
        CONJURE_CHECK_ERROR(refused, assets_error::IO_ERROR);
        CHECK(refused.get_error().message().find("'assets/prop.ta' changed during deletion") != std::string::npos);
        CHECK(fixture.probe.count(operation::REMOVE, "") == 0);
        CHECK(fixture.database->revision() == revision);
        CHECK(fixture.database->find_by_path("assets://prop.ta") == id);
        CHECK(file_contents(*fixture.fileSystem) == expected);
    }

    TEST_CASE("regression - a failed delete keeps a new occupant and reports the saved original") {
        using operation = probe_file_system::operation;
        pipeline_fixture fixture(PROBED_DATABASE);
        fixture.write_source("prop.ta", "original");
        fixture.scan_and_import();
        const asset_id id = fixture.id_of("prop.ta");
        const u64 revision = fixture.database->revision();
        const auto meta = fixture.fileSystem->read_file("assets/prop.ta.meta");
        CONJURE_REQUIRE_OK(meta);
        // Both files have moved and the sidecar has been removed. The source removal then fails.
        fixture.probe.before_call(operation::REMOVE, 2, [&] {
            fixture.write_source("prop.ta", "new occupant");
        });
        fixture.probe.fail_call(operation::REMOVE, "", 2);
        const auto refused = fixture.database->delete_asset(id);
        REQUIRE_FALSE(refused.has_value());
        CONJURE_CHECK_ERROR(refused, assets_error::IO_ERROR);
        const std::string &message = refused.get_error().message();
        CHECK(message.find("a new file occupies its path") != std::string::npos);
        CHECK(fixture.database->revision() == revision);
        CHECK(fixture.database->find_by_path("assets://prop.ta") == id);
        const auto source = fixture.fileSystem->read_text_file("assets/prop.ta");
        CONJURE_REQUIRE_OK(source);
        CHECK(source.value() == "new occupant");
        const auto restored = fixture.fileSystem->read_file("assets/prop.ta.meta");
        CONJURE_REQUIRE_OK(restored);
        CHECK(restored.value() == meta.value());
        usize saved = 0;
        for (const auto &[path, bytes] : file_contents(*fixture.fileSystem)) {
            if (path.find(".tmp-delete-") != std::string::npos) {
                CHECK(bytes == "original");
                CHECK(message.find(path) != std::string::npos);
                ++saved;
            }
        }
        CHECK(saved == 1);
    }

    TEST_CASE("regression - deleting a stale record never removes another asset at its path") {
        pipeline_fixture fixture = {};
        fixture.write_source("prop.ta", "old");
        fixture.scan_and_import();
        const asset_id prop = fixture.id_of("prop.ta");
        SUBCASE("another file and sidecar before the watcher runs") {
            write_committed_meta(*fixture.fileSystem, "assets/prop.ta", 913);
        }
        SUBCASE("the replacement has no sidecar") {
            CONJURE_REQUIRE_OK(fixture.fileSystem->remove("assets/prop.ta.meta"));
        }
        SUBCASE("the missing source returned before registration") {
            CONJURE_REQUIRE_OK(fixture.database->mark_source_missing(prop));
        }
        fixture.write_source("prop.ta", "replacement");
        const auto before = file_contents(*fixture.fileSystem);
        const u64 revision = fixture.database->revision();
        const auto deleted = fixture.database->delete_asset(prop);
        CHECK_FALSE(deleted.has_value());
        CHECK(fixture.database->revision() == revision);
        CHECK(file_contents(*fixture.fileSystem) == before);
    }

    TEST_CASE("regression - deleting a transient record leaves a repaired sidecar alone") {
        pipeline_fixture fixture = {};
        fixture.write_source("prop.ta", "old");
        CONJURE_REQUIRE_OK(fixture.fileSystem->write_text_file("assets/prop.ta.meta", "{ nope"));
        CONJURE_REQUIRE_OK(fixture.database->scan());
        const asset_id prop = fixture.id_of("prop.ta");
        REQUIRE(fixture.database->status_of(prop) == asset_record_status::META_INVALID);
        write_committed_meta(*fixture.fileSystem, "assets/prop.ta", 913);
        const auto before = file_contents(*fixture.fileSystem);
        CONJURE_CHECK_ERROR(fixture.database->delete_asset(prop), assets_error::IO_ERROR);
        CHECK(fixture.database->find_by_path("assets://prop.ta") == prop);
        CHECK(file_contents(*fixture.fileSystem) == before);
    }

    TEST_CASE("regression - a delete leftover keeps its source or sidecar name when it fits") {
        using operation = probe_file_system::operation;
        pipeline_fixture fixture(PROBED_DATABASE);
        std::string source = "stone.ta";
        std::string prefix = {};
        usize failRename = 3;   // after staging both files, rollback restores the source first
        SUBCASE("source") {
            prefix = "assets/stone.ta.tmp-delete-";
        }
        SUBCASE("rewritten sidecar") {
            failRename = 4;
            prefix = "assets/stone.ta.meta.tmp-delete-";
        }
        SUBCASE("long source") {
            source = std::string(210, 'a') + ".ta";
            prefix = "assets/.tmp-delete-";
        }
        SUBCASE("a sidecar whose atomic recovery write needs room for a second suffix") {
            source = std::string(170, 'a') + ".ta";
            failRename = 4;
            prefix = "assets/.tmp-delete-";
        }
        fixture.write_source(source, "original");
        fixture.scan_and_import();
        fixture.probe.fail_call(operation::REMOVE, "", 2);
        fixture.probe.fail_call(operation::RENAME, "", failRename);
        const auto refused = fixture.database->delete_asset(fixture.id_of(source));
        REQUIRE_FALSE(refused.has_value());
        usize saved = 0;
        for (const auto &[path, bytes] : file_contents(*fixture.fileSystem)) {
            if (path.find(".tmp-delete-") != std::string::npos) {
                REQUIRE(path.starts_with(prefix));
                CHECK(asset_id::parse(std::string_view(path).substr(prefix.size())).has_value());
                CHECK_FALSE(bytes.empty());
                CHECK(refused.get_error().message().find(path) != std::string::npos);
                ++saved;
            }
        }
        CHECK(saved == 1);
    }

    TEST_CASE("regression - scan warns once per delete leftover and leaves each one for recovery") {
        pipeline_fixture fixture = {};
        const std::array leftovers = {
            std::format("art/stone.ta.tmp-delete-{}", test_id(1)),
            std::format("art/stone.ta.meta.tmp-delete-{}", test_id(2)),
            std::format("art/.tmp-delete-{}", test_id(3))
        };
        for (const std::string &name : leftovers) {
            fixture.write_source(name, "recover");
        }
        fixture.write_source(std::format("art/other.ta.tmp-{}", test_id(4)), "ordinary temporary");
        fixture.write_source("art/other.ta.tmp-delete-invalid", "unrelated");
        conjure::testing::log_capture logs = {};
        const auto scanned = fixture.database->scan();
        CONJURE_REQUIRE_OK(scanned);
        CHECK(scanned.value().filesScanned == 0);
        CHECK(scanned.value().metasCreated == 0);
        CHECK(fixture.database->record_count() == 0);
        CHECK(logs.count(core::log_level::WARN) == leftovers.size());
        for (const std::string &name : leftovers) {
            CHECK(logs.contains(core::log_level::WARN, "assets://" + name));
            const auto saved = fixture.fileSystem->read_text_file("assets/" + name);
            CONJURE_REQUIRE_OK(saved);
            CHECK(saved.value() == "recover");
        }
    }

    TEST_CASE("regression - a failed rollback of an asset delete names the file kept for recovery") {
        using operation = probe_file_system::operation;
        pipeline_fixture fixture(PROBED_DATABASE);
        fixture.write_source("prop.ta", "kept");
        fixture.scan_and_import();
        const asset_id prop = fixture.id_of("prop.ta");
        const auto meta = fixture.fileSystem->read_file("assets/prop.ta.meta");
        CONJURE_REQUIRE_OK(meta);
        // Both names move. The source removal then fails and only the source can move back.
        fixture.probe.fail_call(operation::REMOVE, "", 2);
        fixture.probe.fail_call(operation::RENAME, "", 4);
        const auto refused = fixture.database->delete_asset(prop);
        REQUIRE_FALSE(refused.has_value());
        CHECK(fixture.database->find_by_path("assets://prop.ta") == prop);
        CHECK(refused.get_error().message().find("assets/prop.ta.meta") != std::string::npos);
        const auto source = fixture.fileSystem->read_text_file("assets/prop.ta");
        CONJURE_REQUIRE_OK(source);
        CHECK(source.value() == "kept");
        bool found = false;
        for (const auto &[path, bytes] : file_contents(*fixture.fileSystem)) {
            if (path.find(".tmp-") != std::string::npos && bytes == text_of(meta.value())) {
                CHECK(refused.get_error().message().find(path) != std::string::npos);
                found = true;
            }
        }
        CHECK(found);
    }

    TEST_CASE("regression - a native asset delete recovers after the first rollback write also fails") {
        using operation = probe_file_system::operation;
        pipeline_fixture fixture = {};
        const conjure::testing::temp_directory directory("assets_delete");
        core::vfs::native_file_system disk(directory.path());
        probe_file_system probe(disk);
        asset_database database(probe, fixture.importers, fixture.manager->types(), &fixture.jobs);
        CONJURE_REQUIRE_OK(database.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(database.open(".conjure/cache", "test"));
        const auto asset = database.create_asset("assets://prop.ta", test_importer::ID, bytes_of("kept"));
        CONJURE_REQUIRE_OK(asset);
        // Exercise the retained reader path too. Whitespace is valid JSON and must come back verbatim.
        const auto sidecar = disk.read_text_file("assets/prop.ta.meta");
        CONJURE_REQUIRE_OK(sidecar);
        CONJURE_REQUIRE_OK(disk.write_text_file("assets/prop.ta.meta", sidecar.value() + std::string(8192, ' ')));
        const auto before = file_contents(disk);
        const u64 revision = database.revision();
        {
            // On Windows an unrelated reader can hold the removed name pending deletion. A fresh
            // sibling lets recovery proceed even when the first attempt to write it fails.
            const auto reader = disk.open_read("assets/prop.ta.meta");
            CONJURE_REQUIRE_OK(reader);
            probe.fail_call(operation::REMOVE, "", 2);
            probe.fail_call(operation::WRITE_FILE_ATOMIC, "", 1);
            const auto refused = database.delete_asset(asset.value());
            REQUIRE_FALSE(refused.has_value());
            CHECK(refused.get_error().message().find("assets/prop.ta.meta") != std::string::npos);
            CHECK(database.revision() == revision);
            CHECK(database.find_by_path("assets://prop.ta") == asset.value());
        }
        CHECK(file_contents(disk) == before);
    }

    TEST_CASE("asset_database - write_meta refreshes the settings hash and marks the source stale") {
        pipeline_fixture fixture = {};
        fixture.write_source("a.ta", "lower");
        fixture.scan_and_import();
        const asset_id id = fixture.id_of("a.ta");
        CHECK(fixture.database->stale_ids().empty());
        const u64 settingsBefore = fixture.database->find(id)->settingsHash;

        core::result<asset_meta> meta = fixture.database->read_meta(id);
        CONJURE_REQUIRE_OK(meta);
        asset_meta edited = meta.value();
        edited.settings = core::json::object({{"upper", true}});
        CONJURE_REQUIRE_OK(fixture.database->write_meta(id, edited));
        CHECK(fixture.database->find(id)->settingsHash != settingsBefore);
        CHECK(fixture.database->stale_ids() == std::vector<asset_id>{id});
        CONJURE_REQUIRE_OK(fixture.database->import_stale(fixture.jobs));
        CHECK(text_of(fixture.cache().read(id).value().payload) == "LOWER");
        CONJURE_CHECK_ERROR(fixture.database->write_meta(test_id(9), edited), assets_error::NOT_FOUND);
        CONJURE_CHECK_ERROR(fixture.database->read_meta(test_id(9)), assets_error::NOT_FOUND);
    }

    TEST_CASE("asset_database - an unknown setting already on disk imports with a warning naming the key") {
        pipeline_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.importers.register_importer(std::make_unique<shout_importer>()));
        fixture.write_source("text.ta", "warn soft\nquiet");
        CONJURE_REQUIRE_OK(fixture.database->scan());
        const asset_id id = fixture.id_of("text.ta");
        auto meta = fixture.database->read_meta(id);
        CONJURE_REQUIRE_OK(meta);
        meta.value().importerId = std::string(shout_importer::ID);
        meta.value().settings = core::json::object({{"upper", true}, {"uppper", true}});
        CONJURE_REQUIRE_OK(write_asset_meta(*fixture.fileSystem, "assets/text.ta.meta", meta.value()));
        const auto before = fixture.fileSystem->read_file("assets/text.ta.meta");
        CONJURE_REQUIRE_OK(before);

        const auto result = fixture.database->import(std::array{id}, fixture.jobs);
        CONJURE_REQUIRE_OK(result);
        CHECK(result.value().sourcesImported == 1);
        const auto cooked = fixture.cache().read(id);
        CONJURE_REQUIRE_OK(cooked);
        CHECK(text_of(cooked.value().payload) == "QUIET");
        const auto after = fixture.fileSystem->read_file("assets/text.ta.meta");
        CONJURE_REQUIRE_OK(after);
        CHECK(after.value() == before.value());
        REQUIRE(result.value().warnings.size() == 2);
        CHECK(result.value().warnings.front().find("assets://text.ta") != std::string::npos);
        CHECK(result.value().warnings.front().find("uppper") != std::string::npos);
        const import_diagnostics messages = fixture.database->last_import(id);
        REQUIRE(messages.warnings.size() == 2);
        CHECK(messages.warnings.front().find("uppper") != std::string::npos);
        CHECK(messages.warnings.back() == "soft");

        // Importers that do not publish a list have no closed set of keys to check against.
        meta.value().importerId = std::string(test_importer::ID);
        CONJURE_REQUIRE_OK(write_asset_meta(*fixture.fileSystem, "assets/text.ta.meta", meta.value()));
        CONJURE_REQUIRE_OK(fixture.database->import(std::array{id}, fixture.jobs));
        CHECK(fixture.database->last_import(id).warnings == std::vector<std::string>{"soft"});
    }

    TEST_CASE("asset_database - set_importer imports a source with an importer that does not claim its extension") {
        pipeline_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.importers.register_importer(std::make_unique<shout_importer>()));
        fixture.write_source("a.ta", "lower");
        fixture.scan_and_import();
        const asset_id id = fixture.id_of("a.ta");
        // By extension the source belongs to the importer that claims ".ta".
        CHECK(fixture.database->find(id)->importerId == test_importer::ID);
        CHECK(text_of(fixture.cache().read(id).value().payload) == "lower");

        // "Import as": the meta names the other importer with its version and default settings, the uuid stays
        // and the asset is stale until it is imported again.
        CONJURE_REQUIRE_OK(fixture.database->set_importer(id, shout_importer::ID));
        CHECK(fixture.database->find(id)->importerId == shout_importer::ID);
        CHECK(fixture.database->find(id)->importerVersion == 3);
        core::result<asset_meta> meta = fixture.database->read_meta(id);
        CONJURE_REQUIRE_OK(meta);
        CHECK(meta.value().id == id);
        CHECK(meta.value().importerId == shout_importer::ID);
        CHECK(meta.value().importerVersion == 3);
        CHECK(meta.value().settings.root()["upper"].as_bool(false));
        CHECK(fixture.database->stale_ids() == std::vector<asset_id>{id});
        CONJURE_REQUIRE_OK(fixture.database->import_stale(fixture.jobs));
        CHECK(text_of(fixture.cache().read(id).value().payload) == "LOWER");

        // Naming the importer the meta already has keeps the settings the user gave it.
        asset_meta edited = meta.value();
        edited.settings = core::json::object({{"upper", false}});
        CONJURE_REQUIRE_OK(fixture.database->write_meta(id, edited));
        CONJURE_REQUIRE_OK(fixture.database->set_importer(id, shout_importer::ID));
        CHECK_FALSE(fixture.database->read_meta(id).value().settings.root()["upper"].as_bool(true));

        // The meta wins at the next scan: the extension's importer does not take the file back.
        CONJURE_REQUIRE_OK(fixture.database->scan());
        CHECK(fixture.database->find(id)->importerId == shout_importer::ID);

        CONJURE_CHECK_ERROR(fixture.database->set_importer(id, "conjure.test.nope"), assets_error::NO_IMPORTER);
        CHECK(fixture.database->find(id)->importerId == shout_importer::ID);
        const core::result<void> unknownAsset = fixture.database->set_importer(test_id(9), shout_importer::ID);
        CONJURE_CHECK_ERROR(unknownAsset, assets_error::NOT_FOUND);
    }

    TEST_CASE("asset_database - corrupt metas are never overwritten and loads of them fail") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        fixture.write_source("broken.ta", "x");
        CONJURE_REQUIRE_OK(fixture.fileSystem->write_file("assets/broken.ta.meta", bytes_of("{ nope")));
        core::result<scan_report> report = fixture.database->scan();
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().invalidMetas == 1);
        const asset_id id = fixture.id_of("broken.ta");
        CHECK(fixture.database->find(id)->status == asset_record_status::META_INVALID);
        CHECK(fixture.fileSystem->read_text_file("assets/broken.ta.meta").value() == "{ nope");
        CHECK(fixture.database->stale_ids().empty());
        CHECK(logs.contains(core::log_level::WARN, "broken.ta"));

        CONJURE_REQUIRE_OK(fixture.database->scan());
        CHECK(fixture.id_of("broken.ta") == id);   // the transient id is stable across rescans
    }

    TEST_CASE("asset_database - lookups from jobs during a scan are consistent [parallel]") {
        pipeline_fixture fixture(4);
        for (u32 index = 0; index < 40; ++index) {
            fixture.write_source("many/" + std::to_string(index) + ".ta", "content " + std::to_string(index));
        }
        fixture.scan_and_import();
        const asset_id probe = fixture.id_of("many/7.ta");

        std::atomic<bool> stop = false;
        std::atomic<u32> lookups = 0;
        std::atomic<u32> mismatches = 0;
        const core::jobs::job_handle readers = fixture.jobs.schedule([&]() {
            while (!stop.load(std::memory_order_acquire)) {
                const std::optional<asset_record> record = fixture.database->find(probe);
                if (!record.has_value() || record->relativePath != "many/7.ta") {
                    mismatches.fetch_add(1, std::memory_order_relaxed);
                }
                static_cast<void>(fixture.database->records());
                static_cast<void>(fixture.database->find_by_path("assets://many/3.ta"));
                lookups.fetch_add(1, std::memory_order_relaxed);
            }
        });
        // A busy machine may start the job late. Without this the rounds could be over before the first lookup.
        while (lookups.load() == 0) {
            std::this_thread::yield();
        }
        for (u32 round = 0; round < 5; ++round) {
            fixture.write_source("many/" + std::to_string(round) + ".ta", "changed " + std::to_string(round));
            CONJURE_REQUIRE_OK(fixture.database->scan());
            CONJURE_REQUIRE_OK(fixture.database->import_stale(fixture.jobs));
        }
        stop.store(true, std::memory_order_release);
        fixture.jobs.wait(readers);
        CHECK(mismatches.load() == 0);
        CHECK(lookups.load() > 0);
    }

    TEST_CASE("regression - a source re-created with a fresh meta at a known path takes the meta's uuid") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        fixture.write_source("a.ta", "A");
        fixture.scan_and_import();
        const asset_id original = fixture.id_of("a.ta");
        CONJURE_REQUIRE_OK(fixture.fileSystem->remove("assets/a.ta"));
        CONJURE_REQUIRE_OK(fixture.fileSystem->remove("assets/a.ta.meta"));
        fixture.write_source("a.ta", "a new asset");

        core::result<scan_report> report = fixture.database->scan();
        CONJURE_REQUIRE_OK(report);
        const core::result<asset_meta> meta = read_asset_meta(*fixture.fileSystem, "assets/a.ta.meta");
        CONJURE_REQUIRE_OK(meta);
        CHECK(meta.value().id != original);
        CHECK(fixture.id_of("a.ta") == meta.value().id);
        CHECK(report.value().metasCreated == 1);
        CHECK(report.value().recordsAdded == 1);
        CHECK(fixture.database->find(original)->status == asset_record_status::MISSING_SOURCE);
        const std::optional<asset_record> fresh = fixture.database->find(meta.value().id);
        REQUIRE(fresh.has_value());
        CHECK(fresh->type == asset_type_id::INVALID);   // inherits nothing from the previous asset
        CHECK(fixture.database->stale_ids() == std::vector<asset_id>{meta.value().id});
        CHECK_FALSE(logs.contains(core::log_level::ERR, "uuid changed"));

        // The broken identity is named once, by both uuids.
        CHECK(logs.contains(core::log_level::WARN, "its .meta was missing, so it is a new asset"));
        CHECK(logs.contains(core::log_level::WARN, std::format("{}", original)));
        CHECK(logs.contains(core::log_level::WARN, std::format("{}", meta.value().id)));
        CONJURE_REQUIRE_OK(fixture.database->scan());
        CHECK(logs.count(core::log_level::WARN) == 1);
    }

    TEST_CASE("regression - a source and meta moved onto a known path keep their own uuid") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        fixture.write_source("a.ta", "A");
        fixture.write_source("b.ta", "B");
        fixture.scan_and_import();
        const asset_id a = fixture.id_of("a.ta");
        const asset_id b = fixture.id_of("b.ta");
        CONJURE_REQUIRE_OK(fixture.fileSystem->remove("assets/a.ta"));
        CONJURE_REQUIRE_OK(fixture.fileSystem->remove("assets/a.ta.meta"));
        CONJURE_REQUIRE_OK(fixture.fileSystem->rename("assets/b.ta", "assets/a.ta"));
        CONJURE_REQUIRE_OK(fixture.fileSystem->rename("assets/b.ta.meta", "assets/a.ta.meta"));

        CONJURE_REQUIRE_OK(fixture.database->scan());
        CHECK(fixture.id_of("a.ta") == b);
        CHECK(fixture.database->find(b)->status == asset_record_status::OK);
        CHECK(fixture.database->find(b)->type == asset_type_traits<test_asset>::id());   // the moved asset's state
        CHECK(fixture.database->find(a)->status == asset_record_status::MISSING_SOURCE);
        CHECK_FALSE(fixture.database->find_by_path("assets://b.ta").has_value());
        CHECK_FALSE(logs.contains(core::log_level::ERR, "uuid changed"));
        CHECK_FALSE(logs.contains(core::log_level::WARN, "its .meta was missing"));
    }

    TEST_CASE("regression - a missing meta at a known path is not reported when its uuid moved elsewhere") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        fixture.write_source("a.ta", "A");
        fixture.scan_and_import();
        const asset_id a = fixture.id_of("a.ta");
        CONJURE_REQUIRE_OK(fixture.fileSystem->rename("assets/a.ta", "assets/b.ta"));
        CONJURE_REQUIRE_OK(fixture.fileSystem->rename("assets/a.ta.meta", "assets/b.ta.meta"));
        fixture.write_source("a.ta", "a new asset");

        CONJURE_REQUIRE_OK(fixture.database->scan());
        CHECK(fixture.id_of("b.ta") == a);
        CHECK(fixture.id_of("a.ta") != a);
        CHECK_FALSE(logs.contains(core::log_level::WARN, "its .meta was missing"));
    }

    TEST_CASE("regression - a meta hand-edited to the uuid of another live asset is still refused") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        fixture.write_source("a.ta", "A");
        fixture.write_source("b.ta", "B");
        fixture.scan_and_import();
        const asset_id a = fixture.id_of("a.ta");
        const asset_id b = fixture.id_of("b.ta");
        core::result<asset_meta> meta = read_asset_meta(*fixture.fileSystem, "assets/a.ta.meta");
        CONJURE_REQUIRE_OK(meta);
        asset_meta edited = meta.value();
        edited.id = b;
        CONJURE_REQUIRE_OK(write_asset_meta(*fixture.fileSystem, "assets/a.ta.meta", edited));

        CONJURE_REQUIRE_OK(fixture.database->scan());
        CHECK(fixture.id_of("a.ta") == a);
        CHECK(fixture.id_of("b.ta") == b);
        CHECK(fixture.database->find(a)->status == asset_record_status::OK);
        CHECK(fixture.database->find(b)->status == asset_record_status::OK);
        CHECK(logs.count(core::log_level::ERR) == 1);
        CHECK(logs.contains(core::log_level::ERR, "uuid changed"));
    }

    TEST_CASE("asset_database - a snapshot whose record count exceeds its bytes is ignored without reserving for it") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        fixture.write_source("a.ta", "A");

        // "CJDB", format version 1, no mounts, then a record count of 2^24 and nothing else.
        const std::vector<std::byte> forged = {
          std::byte{'C'}, std::byte{'J'}, std::byte{'D'}, std::byte{'B'},
          std::byte{1}, std::byte{0}, std::byte{0}, std::byte{0},
          std::byte{0}, std::byte{0}, std::byte{0}, std::byte{0},
          std::byte{0}, std::byte{0}, std::byte{0}, std::byte{1}
        };
        CONJURE_REQUIRE_OK(fixture.fileSystem->write_file(".conjure/cache/db.bin", forged));
        asset_database forgedCount(*fixture.fileSystem, fixture.importers, fixture.manager->types());
        CONJURE_REQUIRE_OK(forgedCount.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(forgedCount.add_mount("engine", "engine"));

        conjure::testing::allocation_scope scope = {};
        CONJURE_REQUIRE_OK(forgedCount.open(".conjure/cache", "test"));
        const u64 allocatedBytes = scope.allocated_bytes();
        CHECK(allocatedBytes < 16ull * 1024 * 1024);
        CHECK(forgedCount.record_count() == 0);
        CHECK(logs.contains(core::log_level::INFO, "snapshot not used"));
        CONJURE_REQUIRE_OK(forgedCount.scan());
        CHECK(forgedCount.record_count() == 1);
    }

    TEST_CASE("regression - add_file, create_asset and move_asset refuse paths that leave the mount") {
        pipeline_fixture fixture = {};
        fixture.write_source("a.ta", "A");
        fixture.scan_and_import();
        const asset_id a = fixture.id_of("a.ta");
        CONJURE_REQUIRE_OK(fixture.fileSystem->write_file("present.ta", bytes_of("outside the mount")));
        CONJURE_CHECK_ERROR(fixture.database->add_file("assets://../present.ta"), core::error_code::INVALID_ARGUMENT);
        CHECK_FALSE(fixture.fileSystem->exists("present.ta.meta"));

        const std::vector<std::string> escaping = {
          "assets://../outside.ta",
          "assets://a/../../outside.ta",
          "assets:///abs.ta",
          "assets://C:/abs.ta",
          "assets://..",
        };
        for (const std::string &path : escaping) {
            CAPTURE(path);
            CONJURE_CHECK_ERROR(fixture.database->add_file(path), core::error_code::INVALID_ARGUMENT);
            CONJURE_CHECK_ERROR(
              fixture.database->create_asset(path, test_importer::ID, bytes_of("x")),
              core::error_code::INVALID_ARGUMENT
            );
            CONJURE_CHECK_ERROR(fixture.database->move_asset(a, path), core::error_code::INVALID_ARGUMENT);
        }
        CHECK_FALSE(fixture.fileSystem->exists("outside.ta"));
        CHECK_FALSE(fixture.fileSystem->exists("outside.ta.meta"));
        CHECK(fixture.fileSystem->exists("assets/a.ta"));
        CHECK(fixture.fileSystem->exists("assets/a.ta.meta"));
        CHECK(fixture.database->asset_path_of(a) == "assets://a.ta");

        // A path that only passes through a parent directory stays inside and is fine.
        const std::string_view inside = "assets://sub/../inside.ta";
        CONJURE_REQUIRE_OK(fixture.database->create_asset(inside, test_importer::ID, bytes_of("x")));
        CHECK(fixture.fileSystem->exists("assets/inside.ta"));
    }

    TEST_CASE("regression - deleting an unportable name directs the user to the file manager") {
        pipeline_fixture fixture(PROBED_DATABASE);
        // A trailing dot is not portable, but the committed sidecar "prop.ta..meta" is.
        fixture.write_source("prop.ta", "original");
        fixture.probe.show_as("assets/prop.ta", "assets/prop.ta.");
        write_committed_meta(*fixture.fileSystem, "assets/prop.ta.", 913);
        CONJURE_REQUIRE_OK(fixture.database->scan());
        const asset_id id = fixture.id_of("prop.ta.");
        REQUIRE(id == test_id(913));
        const u64 revision = fixture.database->revision();
        const auto check = [&](const auto &refused) {
            REQUIRE_FALSE(refused.has_value());
            CONJURE_CHECK_ERROR(refused, core::error_code::INVALID_ARGUMENT);
            const std::string &message = refused.get_error().message();
            CHECK(message.find("prop.ta.") != std::string::npos);
            CHECK(message.find("Rename") != std::string::npos);
            CHECK(message.find("file manager") != std::string::npos);
        };
        SUBCASE("the source and sidecar are both present") {
            const auto before = file_contents(*fixture.fileSystem);
            check(fixture.database->delete_asset(id));
            CHECK(file_contents(*fixture.fileSystem) == before);
        }
        SUBCASE("a missing source must also be restorable for undo") {
            CONJURE_REQUIRE_OK(fixture.fileSystem->remove("assets/prop.ta"));
            const auto before = file_contents(*fixture.fileSystem);
            check(fixture.database->capture_missing_asset(id));
            CHECK(file_contents(*fixture.fileSystem) == before);
        }
        CHECK(fixture.database->revision() == revision);
        CHECK(fixture.database->find_by_path("assets://prop.ta.") == id);
    }

    TEST_CASE("regression - a source whose name is not portable gets no meta, and a line that says to rename it") {
        // A file another program put in the folder, on a platform that takes its name. No file system here
        // creates such a name, so the probe shows three ordinary files under other names. The meta of "x." is
        // "x..meta", a name every platform takes: it was written, and the file became an asset that a
        // checkout on Windows cannot hold. Any other such name failed the write of its meta, and the one line
        // about it named the meta, not the file, and did not say what to do.
        conjure::testing::log_capture logs = {};
        pipeline_fixture fixture(PROBED_DATABASE);
        fixture.write_source("first.ta", "one");
        fixture.write_source("second.ta", "two");
        fixture.write_source("plain.ta", "plain");
        fixture.probe.show_as("assets/first.ta", "assets/ends with a dot.");
        fixture.probe.show_as("assets/second.ta", "assets/art/what?.ta");

        const core::result<scan_report> scanned = fixture.database->scan();
        CONJURE_REQUIRE_OK(scanned);
        CHECK(scanned.value().filesScanned == 3);
        CHECK(scanned.value().metasCreated == 1);   // plain.ta
        CHECK(scanned.value().invalidMetas == 2);
        CHECK(logs.contains(
          core::log_level::WARN,
          "'assets://ends with a dot.' has a name that is not portable: 'ends with a dot.'; rename the file to make it "
          "an asset"
        ));
        CHECK(logs.contains(
          core::log_level::WARN,
          "'assets://art/what?.ta' has a name that is not portable: 'what?.ta'; rename the file to make it an asset"
        ));
        CHECK_FALSE(fixture.fileSystem->exists("assets/ends with a dot..meta"));
        const std::optional<asset_id> dotted = fixture.database->find_by_path("assets://ends with a dot.");
        const std::optional<asset_id> odd = fixture.database->find_by_path("assets://art/what?.ta");
        REQUIRE(dotted.has_value());
        REQUIRE(odd.has_value());
        CHECK(fixture.database->status_of(*dotted) == std::optional(asset_record_status::META_INVALID));
        CHECK(fixture.database->status_of(*odd) == std::optional(asset_record_status::META_INVALID));
        CHECK(fixture.database->status_of(fixture.id_of("plain.ta")) == std::optional(asset_record_status::OK));

        // Hot reload adds a new file through add_file(), which gives the answer create_asset and move_asset
        // give, and writes no meta either.
        fixture.write_source("third.ta", "three");
        fixture.probe.show_as("assets/third.ta", "assets/late ");
        const core::result<asset_id> added = fixture.database->add_file("assets://late ");
        REQUIRE_FALSE(added.has_value());
        CONJURE_CHECK_ERROR(added, core::error_code::INVALID_ARGUMENT);
        CHECK(added.get_error().message() == "'assets://late ' has a name that is not portable: 'late '");
        CHECK_FALSE(fixture.fileSystem->exists("assets/late .meta"));
        CHECK_FALSE(fixture.database->find_by_path("assets://late ").has_value());
        CHECK(fixture.database->record_count() == 3);
    }

    TEST_CASE("regression - code sweep F753: create_asset and move_asset refuse a name that is not portable first") {
        // The file system refuses to create such a name, but move_asset renames the .meta first, and the meta
        // of "x." is "x..meta", a name it takes: the meta moved, the source was refused and the meta had to be
        // moved back (IO_ERROR, and a stranded meta when the way back was refused too). The destination's
        // directory had been created by then as well. Both calls now check every segment before anything is
        // created, moved or written, and answer with the code of a bad argument.
        pipeline_fixture fixture = {};
        fixture.write_source("old/a.ta", "A");
        fixture.scan_and_import();
        const asset_id id = fixture.id_of("old/a.ta");

        const std::vector<std::string> unportable = {
          "assets://x.",
          "assets://fresh/x.",
          "assets://fresh/x.ta ",
          "assets://fresh ./x.ta",
          "assets://fresh/nul.ta",
          "assets://fresh/what?.ta",
          "assets://fresh/a:b.ta",
          "assets://fresh/tab\there.ta",
        };
        for (const std::string &path : unportable) {
            CAPTURE(path);
            CONJURE_CHECK_ERROR(fixture.database->move_asset(id, path), core::error_code::INVALID_ARGUMENT);
            CONJURE_CHECK_ERROR(
              fixture.database->create_asset(path, test_importer::ID, bytes_of("x")),
              core::error_code::INVALID_ARGUMENT
            );
        }
        const core::result<void> moved = fixture.database->move_asset(id, "assets://fresh/x.");
        REQUIRE_FALSE(moved.has_value());
        CHECK_MESSAGE(moved.get_error().message().find("'x.'") != std::string::npos, moved.get_error().message());

        // Nothing was created on the way, not even the directory a destination named, and the pair is where
        // it was.
        CHECK_FALSE(fixture.fileSystem->exists("assets/fresh"));
        CHECK_FALSE(fixture.fileSystem->exists("assets/x..meta"));
        CHECK(fixture.fileSystem->exists("assets/old/a.ta"));
        CHECK(fixture.fileSystem->exists("assets/old/a.ta.meta"));
        CHECK(fixture.database->asset_path_of(id) == "assets://old/a.ta");
        CHECK(fixture.database->record_count() == 1);

        CONJURE_REQUIRE_OK(fixture.database->scan());
        CHECK(fixture.id_of("old/a.ta") == id);
        CHECK(fixture.database->record_count() == 1);

        // A name that only resembles one of them is fine.
        CONJURE_REQUIRE_OK(fixture.database->move_asset(id, "assets://fresh/nulls.x..ta"));
        CHECK(fixture.fileSystem->exists("assets/fresh/nulls.x..ta.meta"));
        CHECK(fixture.id_of("fresh/nulls.x..ta") == id);
    }

    TEST_CASE("regression - a meta that cannot be written leaves its source META_INVALID and the scan succeeds") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        fixture.write_source("a.ta", "A");
        fixture.fileSystem->set_read_only(true);
        core::result<scan_report> report = fixture.database->scan();
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().invalidMetas == 1);
        CHECK(fixture.database->find(fixture.id_of("a.ta"))->status == asset_record_status::META_INVALID);
        CHECK_FALSE(fixture.fileSystem->exists("assets/a.ta.meta"));
        CHECK(logs.contains(core::log_level::WARN, "cannot write its meta"));

        fixture.fileSystem->set_read_only(false);
        CONJURE_REQUIRE_OK(fixture.database->scan());
        const core::result<asset_meta> meta = read_asset_meta(*fixture.fileSystem, "assets/a.ta.meta");
        CONJURE_REQUIRE_OK(meta);
        CHECK(fixture.id_of("a.ta") == meta.value().id);
        CHECK(fixture.database->find(meta.value().id)->status == asset_record_status::OK);

        // A meta naming no importer cannot be given one while the files are read-only: NO_IMPORTER,
        // which is what an import would conclude from the meta on disk, until a writable scan.
        asset_meta bare = {};
        bare.id = test_id(5);
        fixture.write_source("b.ta", "B");
        CONJURE_REQUIRE_OK(write_asset_meta(*fixture.fileSystem, "assets/b.ta.meta", bare));
        fixture.fileSystem->set_read_only(true);
        CONJURE_REQUIRE_OK(fixture.database->scan());
        CHECK(fixture.database->find(test_id(5))->status == asset_record_status::NO_IMPORTER);
        CHECK(logs.contains(core::log_level::WARN, "cannot record importer"));
        fixture.fileSystem->set_read_only(false);
        CONJURE_REQUIRE_OK(fixture.database->scan());
        CHECK(fixture.database->find(test_id(5))->status == asset_record_status::OK);
        CHECK(fixture.database->read_meta(test_id(5)).value().importerId == test_importer::ID);
    }

    TEST_CASE("regression - create_asset removes its source when the meta cannot be written") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        CONJURE_REQUIRE_OK(fixture.database->scan());
        CONJURE_REQUIRE_OK(fixture.fileSystem->create_directories("assets/new.ta.meta"));
        CHECK_FALSE(fixture.database->create_asset("assets://new.ta", test_importer::ID, bytes_of("new")).has_value());
        CHECK_FALSE(fixture.fileSystem->exists("assets/new.ta"));
        CHECK_FALSE(fixture.database->find_by_path("assets://new.ta").has_value());
    }

    TEST_CASE("asset_database - an import reads a side file of another mount and goes stale with it") {
        pipeline_fixture fixture = {};
        core::vfs::memory_file_system content = {};
        CONJURE_REQUIRE_OK(content.write_file("fonts/shared.ta", bytes_of("shared")));
        write_committed_meta(content, "fonts/shared.ta", 2);
        static_cast<void>(fixture.write_source("own.ta", "side engine://fonts/shared.ta\nalpha"));
        asset_database database(*fixture.fileSystem, fixture.importers, fixture.manager->types(), &fixture.jobs);
        CONJURE_REQUIRE_OK(database.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(database.add_mount("engine", "", content, true));
        CONJURE_REQUIRE_OK(database.open(".conjure/cache", "test"));
        CONJURE_REQUIRE_OK(database.scan());
        const core::result<import_report> imported = database.import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(imported);
        CHECK(imported.value().failures.empty());
        const std::optional<asset_id> own = database.find_by_path("assets://own.ta");
        REQUIRE(own.has_value());
        CHECK(database.owners_of_side_file("engine://fonts/shared.ta") == std::vector<asset_id>{*own});

        core::result<scan_report> rescanned = database.scan();
        CONJURE_REQUIRE_OK(rescanned);
        CHECK(rescanned.value().stale.empty());
        CONJURE_REQUIRE_OK(content.write_file("fonts/shared.ta", bytes_of("shared, changed")));
        rescanned = database.scan();
        CONJURE_REQUIRE_OK(rescanned);
        const std::vector<asset_id> &stale = rescanned.value().stale;
        CHECK(std::find(stale.begin(), stale.end(), *own) != stale.end());
    }

    TEST_CASE("asset_database - a read-only mount on its own file system is read through it and never written") {
        pipeline_fixture fixture = {};
        core::vfs::memory_file_system content = {};
        CONJURE_REQUIRE_OK(content.write_file("fonts/a.ta", bytes_of("side shared.ta\nalpha")));
        CONJURE_REQUIRE_OK(content.write_file("fonts/shared.ta", bytes_of("shared")));
        write_committed_meta(content, "fonts/a.ta", 1);
        write_committed_meta(content, "fonts/shared.ta", 2);
        const std::vector<std::pair<std::string, std::string>> before = file_contents(content);

        asset_database database(*fixture.fileSystem, fixture.importers, fixture.manager->types(), &fixture.jobs);
        CONJURE_REQUIRE_OK(database.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(database.add_mount("engine", "", content, true));
        CONJURE_CHECK_ERROR(database.add_mount("engine", "", content, true), core::error_code::ALREADY_EXISTS);
        REQUIRE(database.mounts().size() == 2);
        CHECK(database.mounts()[0].fileSystem == fixture.fileSystem.get());
        CHECK_FALSE(database.mounts()[0].readOnly);
        CHECK(database.mounts()[1].fileSystem == &content);
        CHECK(database.mounts()[1].readOnly);
        CONJURE_REQUIRE_OK(database.open(".conjure/cache", "test"));

        core::result<scan_report> scanned = database.scan();
        CONJURE_REQUIRE_OK(scanned);
        CHECK(scanned.value().metasCreated == 0);
        CHECK(scanned.value().invalidMetas == 0);
        CHECK(database.find_by_path("engine://fonts/a.ta") == test_id(1));
        CHECK(database.find_by_path("engine://fonts/shared.ta") == test_id(2));
        CHECK(database.file_path_of(test_id(1)) == "fonts/a.ta");
        CHECK_FALSE(database.find_by_file_path("fonts/a.ta").has_value());   // not a path of the project's files

        core::result<import_report> imported = database.import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(imported);
        CHECK(imported.value().failures.empty());
        CHECK(imported.value().sourcesImported == 2);
        CHECK(database.type_of(test_id(1)) == asset_type_traits<test_asset>::id());
        CHECK(database.owners_of_side_file("engine://fonts/shared.ta") == std::vector<asset_id>{test_id(1)});
        CHECK(database.cache()->contains(test_id(1)));
        CHECK(fixture.fileSystem->exists(database.cache()->blob_path(test_id(1))));
        CONJURE_CHECK_OK(database.read_meta(test_id(1)));

        // The hashes read the mount's files, so a second scan finds nothing stale; a changed side file does.
        core::result<scan_report> rescanned = database.scan();
        CONJURE_REQUIRE_OK(rescanned);
        CHECK(rescanned.value().stale.empty());
        CHECK(file_contents(content) == before);
        CONJURE_REQUIRE_OK(content.write_file("fonts/shared.ta", bytes_of("shared, changed")));
        rescanned = database.scan();
        CONJURE_REQUIRE_OK(rescanned);
        std::vector<asset_id> stale = rescanned.value().stale;
        std::sort(stale.begin(), stale.end());
        CHECK(stale == std::vector<asset_id>{test_id(1), test_id(2)});

        // Every edit of a read-only mount's asset is refused before anything is written.
        const std::vector<std::pair<std::string, std::string>> edited = file_contents(content);
        CONJURE_CHECK_ERROR(
          database.create_asset("engine://fonts/new.ta", test_importer::ID, bytes_of("new")),
          core::error_code::PERMISSION_DENIED
        );
        CONJURE_CHECK_ERROR(database.move_asset(test_id(1), "assets://moved.ta"), core::error_code::PERMISSION_DENIED);
        CONJURE_CHECK_ERROR(database.delete_asset(test_id(1)), core::error_code::PERMISSION_DENIED);
        CONJURE_CHECK_ERROR(database.write_meta(test_id(1), database.read_meta(test_id(1)).value()),
                            core::error_code::PERMISSION_DENIED);
        CONJURE_REQUIRE_OK(fixture.importers.register_importer(std::make_unique<shout_importer>()));
        CONJURE_CHECK_ERROR(database.set_importer(test_id(1), shout_importer::ID), core::error_code::PERMISSION_DENIED);
        CHECK(file_contents(content) == edited);
        CHECK_FALSE(fixture.fileSystem->exists("assets/moved.ta"));

        // An asset of the writable mount cannot move onto the read-only one either.
        const std::string own = fixture.write_source("own.ta", "own");
        CONJURE_REQUIRE_OK(database.scan());
        const std::optional<asset_id> ownId = database.find_by_path(own);
        REQUIRE(ownId.has_value());
        CONJURE_CHECK_ERROR(database.move_asset(*ownId, "engine://own.ta"), core::error_code::PERMISSION_DENIED);
        CHECK(fixture.fileSystem->exists("assets/own.ta"));

        // Nor onto a writable mount over another file system: a rename cannot cross file systems.
        core::vfs::memory_file_system other = {};
        CONJURE_REQUIRE_OK(database.add_mount("other", "", other, false));
        CONJURE_CHECK_ERROR(database.move_asset(*ownId, "other://own.ta"), core::error_code::INVALID_ARGUMENT);
        CHECK(fixture.fileSystem->exists("assets/own.ta"));
        CHECK_FALSE(other.exists("own.ta"));
        CHECK(database.find_by_path(own) == ownId);
    }

    TEST_CASE("asset_database - a read-only mount's missing or unusable meta is an error naming it, never a write") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        core::vfs::memory_file_system content = {};
        CONJURE_REQUIRE_OK(content.write_file("lost.ta", bytes_of("lost")));
        CONJURE_REQUIRE_OK(content.write_file("broken.ta", bytes_of("broken")));
        CONJURE_REQUIRE_OK(content.write_file("broken.ta.meta", bytes_of("not a meta")));
        CONJURE_REQUIRE_OK(content.write_file("bare.ta", bytes_of("bare")));
        asset_meta bare = {};
        bare.id = test_id(3);
        CONJURE_REQUIRE_OK(write_asset_meta(content, "bare.ta.meta", bare));
        CONJURE_REQUIRE_OK(content.write_file("foreign.ta", bytes_of("foreign")));
        asset_meta foreign = {};
        foreign.id = test_id(4);
        foreign.importerId = "unknown.importer";
        foreign.importerVersion = 1;
        CONJURE_REQUIRE_OK(write_asset_meta(content, "foreign.ta.meta", foreign));
        const std::vector<std::pair<std::string, std::string>> before = file_contents(content);

        asset_database database(*fixture.fileSystem, fixture.importers, fixture.manager->types(), &fixture.jobs);
        CONJURE_REQUIRE_OK(database.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(database.add_mount("engine", "", content, true));
        CONJURE_REQUIRE_OK(database.open(".conjure/cache", "test"));
        core::result<scan_report> scanned = database.scan();
        CONJURE_REQUIRE_OK(scanned);
        CHECK(scanned.value().metasCreated == 0);
        CHECK(scanned.value().invalidMetas == 2);
        CHECK(logs.contains(core::log_level::ERR, "'lost.ta.meta' of the read-only mount 'engine'"));
        CHECK(logs.contains(core::log_level::ERR, "'broken.ta.meta' of the read-only mount 'engine'"));
        CHECK(logs.contains(core::log_level::ERR, "'bare.ta.meta' of the read-only mount 'engine' names no importer"));
        CHECK(logs.contains(
          core::log_level::ERR,
          "'foreign.ta.meta' of the read-only mount 'engine' names importer 'unknown.importer', which is not registered"
        ));
        CHECK(scanned.value().missingImporters == 2);
        const std::optional<asset_id> lost = database.find_by_path("engine://lost.ta");
        REQUIRE(lost.has_value());
        CHECK(database.status_of(*lost) == asset_record_status::META_INVALID);
        CHECK(database.status_of(test_id(3)) == asset_record_status::NO_IMPORTER);
        CHECK(database.status_of(test_id(4)) == asset_record_status::NO_IMPORTER);

        core::result<import_report> imported = database.import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(imported);
        CHECK(imported.value().sourcesImported == 0);

        // A file registered later without its meta is refused the same way.
        CONJURE_REQUIRE_OK(content.write_file("late.ta", bytes_of("late")));
        const core::result<asset_id> late = database.add_file("engine://late.ta");
        REQUIRE_FALSE(late.has_value());
        CHECK(late.get_error().is(assets_error::META_INVALID));
        CHECK(late.get_error().message().find("'late.ta.meta'") != std::string_view::npos);
        CHECK_FALSE(content.exists("late.ta.meta"));
        CONJURE_REQUIRE_OK(content.remove("late.ta"));
        CHECK(file_contents(content) == before);
    }

    TEST_CASE("asset_database - of two sources with one uuid and no known owner the shorter path keeps it") {
        // A fresh clone that holds a model and a copy of it, made with the meta and left unchanged. No snapshot
        // says which is the original. A copy nearly always has the longer name, so the shorter path keeps the
        // uuid, although "robot - Copy.ta" sorts first.
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        for (const std::string_view name : {"robot - Copy.ta", "robot.ta"}) {
            asset_meta meta = {};
            meta.id = test_id(70);
            meta.importerId = std::string(test_importer::ID);
            meta.importerVersion = 1;
            fixture.write_source(name, std::string(name));
            CONJURE_REQUIRE_OK(write_asset_meta(*fixture.fileSystem, "assets/" + std::string(name) + ".meta", meta));
        }
        core::result<scan_report> report = fixture.database->scan();
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().duplicateUuids == 1);
        CHECK(fixture.id_of("robot.ta") == test_id(70));
        const std::optional<asset_id> copy = fixture.database->find_by_path("assets://robot - Copy.ta");
        REQUIRE(copy.has_value());
        CHECK(fixture.database->status_of(*copy) == std::optional(asset_record_status::DUPLICATE_UUID));
        CHECK(logs.contains(core::log_level::WARN, "assets://robot - Copy.ta declares uuid"));
        CHECK(logs.contains(core::log_level::WARN, "already owned by assets://robot.ta; excluded"));
    }

    TEST_CASE("asset_database - a read-only mount's uuid stays its own when a writable mount repeats it") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        core::vfs::memory_file_system content = {};
        CONJURE_REQUIRE_OK(content.write_file("fonts/a.ta", bytes_of("engine copy")));
        write_committed_meta(content, "fonts/a.ta", 1);
        fixture.write_source("fonts/a.ta", "project copy");
        write_committed_meta(*fixture.fileSystem, "assets/fonts/a.ta", 1);

        asset_database database(*fixture.fileSystem, fixture.importers, fixture.manager->types(), &fixture.jobs);
        CONJURE_REQUIRE_OK(database.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(database.add_mount("engine", "", content, true));
        CONJURE_REQUIRE_OK(database.open(".conjure/cache", "test"));
        core::result<scan_report> scanned = database.scan();
        CONJURE_REQUIRE_OK(scanned);
        CHECK(scanned.value().duplicateUuids == 1);
        CHECK(database.find_by_path("engine://fonts/a.ta") == test_id(1));
        CHECK(database.status_of(test_id(1)) == asset_record_status::OK);
        const std::optional<asset_id> copy = database.find_by_path("assets://fonts/a.ta");
        REQUIRE(copy.has_value());
        CHECK(*copy != test_id(1));
        CHECK(database.status_of(*copy) == asset_record_status::DUPLICATE_UUID);
        CHECK(logs.contains(core::log_level::WARN, "assets://fonts/a.ta declares uuid"));
        CHECK(logs.contains(core::log_level::WARN, "already owned by engine://fonts/a.ta; excluded"));

        // The rescan keeps the same owner.
        CONJURE_REQUIRE_OK(database.scan());
        CHECK(database.find_by_path("engine://fonts/a.ta") == test_id(1));
        CHECK(database.find_by_path("assets://fonts/a.ta") == copy);
    }

    TEST_CASE("asset_database - a read-only mount's import that produces sub-assets its meta lacks is an error") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        core::vfs::memory_file_system content = {};
        CONJURE_REQUIRE_OK(content.write_file("robot.ta", bytes_of("sub Body\nrobot")));
        write_committed_meta(content, "robot.ta", 1);
        const std::vector<std::pair<std::string, std::string>> before = file_contents(content);

        asset_database database(*fixture.fileSystem, fixture.importers, fixture.manager->types(), &fixture.jobs);
        CONJURE_REQUIRE_OK(database.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(database.add_mount("engine", "", content, true));
        CONJURE_REQUIRE_OK(database.open(".conjure/cache", "test"));
        CONJURE_REQUIRE_OK(database.scan());
        core::result<import_report> imported = database.import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(imported);
        CHECK(imported.value().failures.empty());
        CHECK(logs.contains(
          core::log_level::ERR,
          "engine://robot.ta: its meta lacks sub-assets the import produced, and the mount 'engine' is read-only"
        ));
        CHECK(file_contents(content) == before);

        // The sub-asset exists for this run only: the meta cannot keep its uuid, so the next import makes another.
        const std::optional<asset_id> body = database.find_by_path("engine://robot.ta#Body");
        REQUIRE(body.has_value());
        CHECK(*body != test_id(1));
        imported = database.import(std::vector<asset_id>{test_id(1)}, fixture.jobs);
        CONJURE_REQUIRE_OK(imported);
        const std::optional<asset_id> reimported = database.find_by_path("engine://robot.ta#Body");
        REQUIRE(reimported.has_value());
        CHECK(*reimported != *body);
        CHECK(file_contents(content) == before);
    }

    TEST_CASE("regression - code sweep F301 a meta write re-checks only the edited source's blobs") {
        using operation = probe_file_system::operation;
        constexpr u32 SOURCE_COUNT = 100;
        pipeline_fixture fixture(PROBED_DATABASE);
        for (u32 index = 0; index < SOURCE_COUNT; ++index) {
            fixture.write_source(std::format("many/{:03}.ta", index), std::format("content {}", index));
        }
        fixture.scan_and_import();
        REQUIRE(fixture.database->stale_ids().empty());
        const asset_id edited = fixture.id_of("many/042.ta");

        // One setting changed in the inspector: only that source's cached files can have gone out of date.
        asset_meta meta = fixture.database->read_meta(edited).value();
        meta.settings = core::json::object({{"upper", true}});
        fixture.probe.reset_counts();
        CONJURE_REQUIRE_OK(fixture.database->write_meta(edited, meta));
        CHECK(fixture.probe.count(operation::OPEN_READ, ".cab") <= 1);
        CHECK(fixture.database->stale_ids() == std::vector<asset_id>{edited});
    }

    TEST_CASE("regression - code sweep F301 a changed importer version is noticed by the next single-asset edit") {
        pipeline_fixture fixture = {};
        fixture.write_source("a.ta", "A");
        fixture.write_source("b.ta", "B");
        fixture.scan_and_import();
        const asset_id first = fixture.id_of("a.ta");
        const asset_id second = fixture.id_of("b.ta");
        REQUIRE(fixture.database->stale_ids().empty());

        // A module brings a newer importer and nothing scans: the next edit of one asset still finds every
        // source of that importer out of date, the edited one and the others.
        CONJURE_REQUIRE_OK(fixture.importers.unregister_importer(std::string(test_importer::ID)));
        CONJURE_REQUIRE_OK(fixture.importers.register_importer(std::make_unique<test_importer>(2)));
        const asset_meta unchanged = fixture.database->read_meta(first).value();
        CONJURE_REQUIRE_OK(fixture.database->write_meta(first, unchanged));
        CHECK(fixture.database->stale_ids() == std::vector<asset_id>{first, second});
    }

    TEST_CASE("asset_database - is_stale answers for a source and its sub-assets") {
        pipeline_fixture fixture = {};
        fixture.write_source("robot.ta", "sub Body\nrobot");
        core::result<asset_id> added = fixture.database->add_file("assets://robot.ta");
        CONJURE_REQUIRE_OK(added);
        const asset_id robot = added.value();
        CHECK(fixture.database->is_stale(robot));   // never imported
        CHECK_FALSE(fixture.database->is_stale(test_id(999)));

        CONJURE_REQUIRE_OK(fixture.database->import(std::vector<asset_id>{robot}, fixture.jobs));
        const std::optional<asset_id> body = fixture.database->find_by_path("assets://robot.ta#Body");
        REQUIRE(body.has_value());
        CHECK_FALSE(fixture.database->is_stale(robot));
        CHECK_FALSE(fixture.database->is_stale(*body));

        // A sub-asset has no answer of its own: it is its source that is imported.
        fixture.write_source("robot.ta", "sub Body\nrobot v2");
        CONJURE_REQUIRE_OK(fixture.database->scan());
        CHECK(fixture.database->is_stale(robot));
        CHECK(fixture.database->is_stale(*body));
        CHECK(fixture.database->stale_ids() == std::vector<asset_id>{robot});

        // A source that cannot import is not stale, and is again once it can.
        CONJURE_REQUIRE_OK(fixture.database->mark_source_missing(*body));
        CHECK_FALSE(fixture.database->is_stale(robot));
        CHECK_FALSE(fixture.database->is_stale(*body));
        CHECK(fixture.database->stale_ids().empty());
        CONJURE_REQUIRE_OK(fixture.database->mark_source_present(robot));
        CHECK(fixture.database->is_stale(robot));
        CHECK(fixture.database->stale_ids() == std::vector<asset_id>{robot});
    }

    TEST_CASE("asset_database - an import or a snapshot hold keeps the batch open") {
        pipeline_fixture fixture(PROBED_DATABASE);
        CHECK_FALSE(fixture.database->has_open_batch());
        fixture.importers.begin_imports();
        CHECK(fixture.database->has_open_batch());
        fixture.database->hold_snapshot();
        fixture.importers.end_imports();
        CHECK(fixture.database->has_open_batch());
        fixture.database->hold_snapshot();
        CONJURE_REQUIRE_OK(fixture.database->release_snapshot());
        CHECK(fixture.database->has_open_batch());
        CONJURE_REQUIRE_OK(fixture.database->release_snapshot());
        CHECK_FALSE(fixture.database->has_open_batch());
    }

    TEST_CASE("asset_database - a snapshot hold nests and writes only when an edit asked") {
        using operation = probe_file_system::operation;
        pipeline_fixture fixture(PROBED_DATABASE);
        fixture.write_source("a.ta", "A");
        fixture.scan_and_import();
        const asset_id a = fixture.id_of("a.ta");
        const auto snapshot_writes = [&fixture]() {
            return fixture.probe.count(operation::WRITE_FILE_ATOMIC, "db.bin");
        };
        fixture.probe.reset_counts();

        // A hold no edit used writes nothing.
        fixture.database->hold_snapshot();
        CONJURE_REQUIRE_OK(fixture.database->release_snapshot());
        CHECK(snapshot_writes() == 0);

        // Edits inside two holds: only the last release writes, once, and what it writes has every edit.
        fixture.write_source("b.ta", "B");
        fixture.database->hold_snapshot();
        CONJURE_REQUIRE_OK(fixture.database->add_file("assets://b.ta"));
        fixture.database->hold_snapshot();
        CONJURE_REQUIRE_OK(fixture.database->mark_source_missing(a));
        CONJURE_REQUIRE_OK(fixture.database->release_snapshot());
        CHECK(snapshot_writes() == 0);
        CONJURE_REQUIRE_OK(fixture.database->release_snapshot());
        CHECK(snapshot_writes() == 1);
        {
            asset_database reopened(*fixture.fileSystem, fixture.importers, fixture.manager->types());
            CONJURE_REQUIRE_OK(reopened.add_mount("assets", "assets"));
            CONJURE_REQUIRE_OK(reopened.add_mount("engine", "engine"));
            CONJURE_REQUIRE_OK(reopened.open(".conjure/cache", "test"));
            CHECK(reopened.status_of(a) == std::optional<asset_record_status>(asset_record_status::MISSING_SOURCE));
            CHECK(reopened.find_by_path("assets://b.ta").has_value());
        }

        // save_snapshot() itself writes at once, and a hold nothing else used adds no second write.
        fixture.database->hold_snapshot();
        CONJURE_REQUIRE_OK(fixture.database->save_snapshot());
        CHECK(snapshot_writes() == 2);
        CONJURE_REQUIRE_OK(fixture.database->release_snapshot());
        CHECK(snapshot_writes() == 2);

        // A write that fails at the release is that release's error, and is not owed afterwards.
        fixture.database->hold_snapshot();
        CONJURE_REQUIRE_OK(fixture.database->mark_source_present(a));
        fixture.probe.fail_call(operation::WRITE_FILE_ATOMIC, "db.bin", 1);
        CONJURE_CHECK_ERROR(fixture.database->release_snapshot(), assets_error::IO_ERROR);
        fixture.database->hold_snapshot();
        CONJURE_REQUIRE_OK(fixture.database->release_snapshot());
        CHECK(snapshot_writes() == 3);   // the refused one; the empty hold after it wrote nothing

        // Without a hold an edit writes at once, as before.
        CONJURE_REQUIRE_OK(fixture.database->mark_source_missing(a));
        CHECK(snapshot_writes() == 4);
    }

    TEST_CASE("regression - #366 saving a cache repair keeps a deferred refusal through edits and shutdown") {
        using operation = probe_file_system::operation;
        pipeline_fixture fixture(PROBED_DATABASE);
        core::vfs::memory_file_system content = {};
        asset_database database(fixture.probe, fixture.importers, fixture.manager->types(), &fixture.jobs);
        CONJURE_REQUIRE_OK(database.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(database.add_mount("engine", "", content, true));
        CONJURE_REQUIRE_OK(database.open(".conjure/cache", "test"));
        fixture.write_source("robot.ta", "sub Body\nrobot");
        fixture.write_source("river.ta", "river");
        CONJURE_REQUIRE_OK(database.scan());
        CONJURE_REQUIRE_OK(database.import_stale(fixture.jobs));
        const asset_id robot = database.find_by_path("assets://robot.ta").value();
        const asset_id body = database.find_by_path("assets://robot.ta#Body").value();
        const asset_id river = database.find_by_path("assets://river.ta").value();

        // Another source takes Body. Robot must be told even if a save records the change before its turn.
        asset_meta committed = {};
        committed.id = test_id(1);
        committed.importerId = std::string(test_importer::ID);
        committed.importerVersion = 1;
        committed.subAssets = {sub_asset_entry{"Body", body}};
        CONJURE_REQUIRE_OK(content.write_file("kit.ta", bytes_of("sub Body\nkit")));
        CONJURE_REQUIRE_OK(write_asset_meta(content, "kit.ta.meta", committed));
        damage_cached_payload(fixture, river);
        bool writable = true;
        bool edit = false;
        bool held = false;
        SUBCASE("the repair alone saves the refusal") {}
        SUBCASE("repairing a third file saves again") {
            edit = true;
        }
        SUBCASE("the repair of the third file is saved at the end of a hold") {
            edit = true;
            held = true;
        }
        SUBCASE("a refused write keeps the old owner and explains the lost request") {
            writable = false;
        }
        if (edit) {
            fixture.write_source("note.ta", "note");
            CONJURE_REQUIRE_OK(fixture.fileSystem->write_file("assets/note.ta.meta", bytes_of("<<<<<<<")));
            conjure::testing::log_capture errors = {};
            errors.allow_errors();
            CONJURE_REQUIRE_OK(database.scan());
            const auto note = database.find_by_path("assets://note.ta");
            REQUIRE(note.has_value());
            CHECK(database.status_of(*note) == asset_record_status::META_INVALID);
        } else {
            CONJURE_REQUIRE_OK(database.scan());
        }
        database.defer_stale_imports();
        REQUIRE(database.is_import_deferred(robot));
        REQUIRE_FALSE(database.is_import_deferred(river));
        fixture.probe.reset_counts();
        if (!writable) {
            fixture.probe.fail_call(operation::WRITE_FILE_ATOMIC, "db.bin", 1);
        }
        fixture.manager->swap_source(std::make_unique<cache_asset_source>(*database.cache(), database));
        fixture.manager->set_cache_repair_hook([&database](const asset_id &id) {
            return database.request_cache_repair(id);
        });
        {
            conjure::testing::log_capture logs = {};
            CONJURE_CHECK_ERROR(fixture.manager->load_blocking(river), assets_error::CACHE_CORRUPT);
            CHECK(logs.count(core::log_level::WARN) == 1);
            CHECK(logs.contains(core::log_level::WARN, "cannot save cache repair") == !writable);
            CHECK(database.is_stale(river) == writable);
        }
        if (edit) {
            write_committed_meta(*fixture.fileSystem, "assets/note.ta", 8);
            if (held) {
                database.hold_snapshot();
            }
            CONJURE_REQUIRE_OK(database.add_file("assets://note.ta"));
            if (held) {
                CHECK(fixture.probe.count(operation::WRITE_FILE_ATOMIC, "db.bin") == 1);
                CONJURE_REQUIRE_OK(database.release_snapshot());
            }
            REQUIRE(database.is_import_deferred(robot));
        }
        fixture.manager->shutdown();
        database.stop_deferring_imports();
        CHECK(fixture.probe.count(operation::WRITE_FILE_ATOMIC, "db.bin") == (edit ? 2u : 1u));

        asset_database restarted(*fixture.fileSystem, fixture.importers, fixture.manager->types(), &fixture.jobs);
        CONJURE_REQUIRE_OK(restarted.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(restarted.add_mount("engine", "", content, true));
        CONJURE_REQUIRE_OK(restarted.open(".conjure/cache", "test"));
        if (edit) {
            CHECK(restarted.find_by_path("assets://note.ta") == test_id(8));
        }
        CONJURE_REQUIRE_OK(restarted.scan());
        CHECK(restarted.is_stale(robot));
        CHECK(restarted.is_stale(river) == writable);
        conjure::testing::log_capture refusals = {};
        refusals.allow_errors();
        const auto imported = restarted.import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(imported);
        REQUIRE(imported->failures.size() == 1);
        CHECK(imported->failures.front().id == robot);
        CHECK(imported->failures.front().message.find("engine://kit.ta#Body") != std::string::npos);
        if (writable) {
            CONJURE_REQUIRE_OK(restarted.cache()->read(river));
        } else {
            CONJURE_CHECK_ERROR(restarted.cache()->read(river), assets_error::CACHE_CORRUPT);
        }
    }

    TEST_CASE("regression - #366 a corrupt part requests one repair of its source without hot reload") {
        using operation = probe_file_system::operation;
        pipeline_fixture fixture(PROBED_DATABASE);
        fixture.write_source("robot.ta", "sub Body\nsub Arm\nrobot");
        fixture.write_source("tree.ta", "tree");
        fixture.scan_and_import();
        const asset_id robot = fixture.id_of("robot.ta");
        const asset_id body = fixture.id_of("robot.ta#Body");
        const asset_id arm = fixture.id_of("robot.ta#Arm");
        fixture.manager->set_cache_repair_hook([&](const asset_id &id) {
            return fixture.database->request_cache_repair(id);
        });
        damage_cached_payload(fixture, body);
        damage_cached_payload(fixture, arm);
        fixture.probe.reset_counts();
        bool writable = true;
        SUBCASE("two damaged parts share the mark") {}
        SUBCASE("a failed atomic write loses the mark and reports the load failure once") {
            writable = false;
            fixture.probe.fail_call(operation::WRITE_FILE_ATOMIC, "db.bin", 1);
        }
        {
            conjure::testing::log_capture logs = {};
            CONJURE_CHECK_ERROR(fixture.manager->load_blocking(body), assets_error::CACHE_CORRUPT);
            CONJURE_CHECK_ERROR(fixture.manager->load_blocking(body), assets_error::CACHE_CORRUPT);
            CHECK(logs.count(core::log_level::WARN) == 1);
            CHECK(logs.contains(core::log_level::WARN, body.to_string()));
            CHECK(logs.contains(core::log_level::WARN, "cannot save cache repair") == !writable);
        }
        if (writable) {
            CONJURE_CHECK_ERROR(fixture.manager->load_blocking(arm), assets_error::CACHE_CORRUPT);
        }
        CHECK(fixture.probe.count(operation::WRITE_FILE_ATOMIC, "db.bin") == 1);
        CHECK(fixture.database->is_stale(robot) == writable);
        CHECK(fixture.database->is_stale(body) == writable);
        CONJURE_REQUIRE_OK(fixture.database->save_snapshot());
        asset_database restarted(*fixture.fileSystem, fixture.importers, fixture.manager->types(), &fixture.jobs);
        CONJURE_REQUIRE_OK(restarted.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(restarted.add_mount("engine", "engine"));
        CONJURE_REQUIRE_OK(restarted.open(".conjure/cache", "test"));
        CONJURE_REQUIRE_OK(restarted.scan());
        if (writable) {
            CHECK(restarted.stale_ids() == std::vector<asset_id>{robot});
            CONJURE_REQUIRE_OK(restarted.import_stale(fixture.jobs));
            CHECK(restarted.stale_ids().empty());
            CONJURE_REQUIRE_OK(restarted.cache()->read(body));
            CONJURE_REQUIRE_OK(restarted.cache()->read(arm));
        } else {
            CHECK(restarted.stale_ids().empty());
            CONJURE_CHECK_ERROR(restarted.cache()->read(body), assets_error::CACHE_CORRUPT);
        }
    }

    TEST_CASE("regression - A9-5 an importer switch whose import could not be written to the cache stays stale") {
        using operation = probe_file_system::operation;
        pipeline_fixture fixture(PROBED_DATABASE);
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        CONJURE_REQUIRE_OK(fixture.importers.register_importer(std::make_unique<twin_importer>()));
        fixture.write_source("a.ta", "text");
        fixture.scan_and_import();
        const asset_id id = fixture.id_of("a.ta");
        const std::vector<std::byte> blobBefore = fixture.fileSystem->read_file(fixture.cache().blob_path(id)).value();

        // "Import as" another importer with the same version and settings: nothing in the cached file tells the
        // two apart, so the record alone knows that an import is owed.
        CONJURE_REQUIRE_OK(fixture.database->set_importer(id, twin_importer::ID));
        REQUIRE(fixture.database->stale_ids() == std::vector<asset_id>{id});

        // The importer runs and the cache cannot take its result. The import is still owed.
        fixture.probe.fail_call(operation::WRITE_FILE, ".cab.tmp", 1);
        core::result<import_report> report = fixture.database->import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().sourcesFailed == 1);
        CHECK(fixture.fileSystem->read_file(fixture.cache().blob_path(id)).value() == blobBefore);
        CHECK(fixture.database->stale_ids() == std::vector<asset_id>{id});

        fixture.probe.clear_failures();
        report = fixture.database->import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().sourcesImported == 1);
        CHECK(fixture.database->stale_ids().empty());
        CHECK(fixture.database->find(id)->importerId == twin_importer::ID);
        CHECK(fixture.database->find(id)->status == asset_record_status::OK);
    }

    TEST_CASE("regression - A9-4 a source that loses a sub-asset record at a scan is imported again and told why") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        core::vfs::memory_file_system content = {};
        asset_database database(*fixture.fileSystem, fixture.importers, fixture.manager->types(), &fixture.jobs);
        CONJURE_REQUIRE_OK(database.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(database.add_mount("engine", "", content, true));
        CONJURE_REQUIRE_OK(database.open(".conjure/cache", "test"));
        fixture.write_source("robot.ta", "sub Body\nrobot");
        CONJURE_REQUIRE_OK(database.scan());
        CONJURE_REQUIRE_OK(database.import_stale(fixture.jobs));
        const asset_id robot = database.find_by_path("assets://robot.ta").value();
        const asset_id body = database.find_by_path("assets://robot.ta#Body").value();
        REQUIRE(database.stale_ids().empty());

        // An update of the read-only content brings an asset whose committed meta has that uuid for a sub-asset.
        // A read-only mount's uuids come first, so the project's asset loses its record.
        asset_meta committed = {};
        committed.id = test_id(1);
        committed.importerId = std::string(test_importer::ID);
        committed.importerVersion = 1;
        committed.subAssets = {sub_asset_entry{"Body", body}};
        CONJURE_REQUIRE_OK(content.write_file("kit.ta", bytes_of("sub Body\nkit")));
        CONJURE_REQUIRE_OK(write_asset_meta(content, "kit.ta.meta", committed));
        CONJURE_REQUIRE_OK(database.scan());
        CHECK(database.find(body)->parentId == test_id(1));
        CHECK_FALSE(database.find_by_path("assets://robot.ta#Body").has_value());

        // Its own cached file is as good as before, so only this makes it stale. The import says who has the uuid.
        CHECK(database.is_stale(robot));
        core::result<import_report> report = database.import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().sourcesImported == 1);   // the read-only asset
        REQUIRE(report.value().failures.size() == 1);
        CHECK(report.value().failures[0].id == robot);
        CHECK(report.value().failures[0].message.find("engine://kit.ta#Body") != std::string::npos);
        CHECK(database.status_of(robot) == std::optional(asset_record_status::IMPORT_FAILED));
        CHECK(text_of(database.cache()->read(body).value().payload) == "Body:kit");

        // Told once: it is not imported at every scan from now on.
        CONJURE_REQUIRE_OK(database.scan());
        CHECK(database.stale_ids().empty());
    }

    TEST_CASE("regression - #389 a mixed mount reserves only the outside plugin's primary and part ids") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        core::vfs::memory_file_system plugins = {};
        asset_database database(*fixture.fileSystem, fixture.importers, fixture.manager->types(), &fixture.jobs);
        CONJURE_REQUIRE_OK(database.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(database.add_mount("modules", "", plugins, false, [](std::string_view path) {
            return path.starts_with("outside/") ? meta_access::READ_ONLY : meta_access::WRITABLE;
        }));
        CONJURE_REQUIRE_OK(database.open(".conjure/cache", "test"));
        CONJURE_REQUIRE_OK(plugins.write_file("outside/model.ta", bytes_of("sub Body\nmodel")));
        asset_meta meta = {};
        meta.id = test_id(1);
        meta.importerId = std::string(test_importer::ID);
        meta.importerVersion = 1;
        meta.subAssets = {sub_asset_entry{"Body", test_id(2)}};
        CONJURE_REQUIRE_OK(write_asset_meta(plugins, "outside/model.ta.meta", meta));
        fixture.write_source("a.ta", "project");
        write_committed_meta(*fixture.fileSystem, "assets/a.ta", 2);
        fixture.write_source("b.ta", "second");
        write_committed_meta(*fixture.fileSystem, "assets/b.ta", 3);
        fixture.write_source("c.ta", "copy");
        write_committed_meta(*fixture.fileSystem, "assets/c.ta", 1);
        CONJURE_REQUIRE_OK(plugins.write_file("local/copy.ta", bytes_of("local")));
        write_committed_meta(plugins, "local/copy.ta", 3);
        CONJURE_REQUIRE_OK(plugins.write_file("local/new.ta", bytes_of("new")));
        const auto scanned = database.scan();
        CONJURE_REQUIRE_OK(scanned);
        CHECK(scanned->duplicateUuids == 3);
        CHECK(database.find_by_path("modules://outside/model.ta") == test_id(1));
        CHECK(database.find_by_path("modules://outside/model.ta#Body") == test_id(2));
        CHECK(database.find_by_path("assets://b.ta") == test_id(3));
        CHECK(plugins.exists("local/new.ta.meta"));
        const auto copy = database.find_by_path("assets://a.ta");
        REQUIRE(copy.has_value());
        CHECK(database.status_of(*copy) == asset_record_status::DUPLICATE_UUID);
        CONJURE_REQUIRE_OK(database.import_stale(fixture.jobs));
        CHECK(text_of(database.cache()->read(test_id(2)).value().payload) == "Body:model");
        CONJURE_REQUIRE_OK(plugins.remove("outside/model.ta"));
        CONJURE_CHECK_ERROR(database.add_file("assets://a.ta"), assets_error::DUPLICATE_UUID);
        CONJURE_CHECK_ERROR(database.add_file("assets://c.ta"), assets_error::DUPLICATE_UUID);
        CHECK(database.find_by_path("modules://outside/model.ta") == test_id(1));
    }

    TEST_CASE("regression - #389 a retry cannot take the id of a dropped plugin part") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        core::vfs::memory_file_system plugins = {};
        asset_database database(*fixture.fileSystem, fixture.importers, fixture.manager->types(), &fixture.jobs);
        CONJURE_REQUIRE_OK(database.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(database.add_mount("modules", "", plugins, false, [](std::string_view) {
            return meta_access::READ_ONLY;
        }));
        CONJURE_REQUIRE_OK(database.open(".conjure/cache", "test"));
        asset_meta supplied = {};
        supplied.id = test_id(1);
        supplied.importerId = std::string(test_importer::ID);
        supplied.importerVersion = 1;
        supplied.subAssets = {sub_asset_entry{"Body", test_id(2)}};
        CONJURE_REQUIRE_OK(plugins.write_file("outside/model.ta", bytes_of("model")));
        CONJURE_REQUIRE_OK(write_asset_meta(plugins, "outside/model.ta.meta", supplied));
        fixture.write_source("copy.ta", "copy");
        asset_meta copy = {};
        copy.id = test_id(2);   // no importer pinned on a refused retry
        CONJURE_REQUIRE_OK(write_asset_meta(*fixture.fileSystem, "assets/copy.ta.meta", copy));
        const auto before = fixture.fileSystem->read_file("assets/copy.ta.meta");
        CONJURE_REQUIRE_OK(before);
        CONJURE_REQUIRE_OK(database.scan());
        const auto refused = database.find_by_path("assets://copy.ta");
        REQUIRE(refused.has_value());
        REQUIRE(database.status_of(*refused) == asset_record_status::DUPLICATE_UUID);
        CONJURE_REQUIRE_OK(database.import_stale(fixture.jobs));
        REQUIRE_FALSE(database.find(test_id(2)).has_value());
        const auto retried = database.add_file("assets://copy.ta");
        CONJURE_CHECK_ERROR(retried, assets_error::DUPLICATE_UUID);
        REQUIRE_FALSE(retried.has_value());
        CHECK(retried.get_error().message().find("modules://outside/model.ta#Body") != std::string::npos);
        CHECK(retried.get_error().message().find("Delete the .meta beside this file") != std::string::npos);
        CHECK(database.find_by_path("assets://copy.ta") == refused);
        CHECK(database.status_of(*refused) == asset_record_status::DUPLICATE_UUID);
        const auto after = fixture.fileSystem->read_file("assets/copy.ta.meta");
        CONJURE_REQUIRE_OK(after);
        CHECK(*after == *before);
        CONJURE_REQUIRE_OK(plugins.write_file("outside/model.ta", bytes_of("sub Body\nmodel")));
        const auto restored = database.import(std::array{test_id(1)}, fixture.jobs);
        CONJURE_REQUIRE_OK(restored);
        REQUIRE(restored->sourcesImported == 1);
        CHECK(database.find_by_path("modules://outside/model.ta#Body") == test_id(2));
        const auto body = database.cache()->read(test_id(2));
        CONJURE_REQUIRE_OK(body);
        CHECK(text_of(body->payload) == "Body:model");
    }

    TEST_CASE("regression - #389 a repaired plugin sidecar that meets a project copy asks for a restart") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        core::vfs::memory_file_system plugins = {};
        const auto mount = [&](asset_database &database) {
            CONJURE_REQUIRE_OK(database.add_mount("assets", "assets"));
            CONJURE_REQUIRE_OK(database.add_mount("modules", "", plugins, false, [](std::string_view) {
                return meta_access::READ_ONLY;
            }));
            CONJURE_REQUIRE_OK(database.open(".conjure/cache", "test"));
        };
        fixture.write_source("copy.ta", "edited");
        write_committed_meta(*fixture.fileSystem, "assets/copy.ta", 1);
        const auto before = fixture.fileSystem->read_file("assets/copy.ta.meta");
        CONJURE_REQUIRE_OK(before);
        CONJURE_REQUIRE_OK(plugins.write_file("outside/model.ta", bytes_of("plugin")));
        CONJURE_REQUIRE_OK(plugins.write_file("outside/model.ta.meta", bytes_of("<<<<<<<")));
        constexpr std::string_view OWNER = "modules://outside/model.ta";
        {
            asset_database database(*fixture.fileSystem, fixture.importers, fixture.manager->types(), &fixture.jobs);
            mount(database);
            CONJURE_REQUIRE_OK(database.scan());
            CONJURE_REQUIRE_OK(database.import_stale(fixture.jobs));
            const auto invalid = database.find_by_path(OWNER);
            REQUIRE(invalid.has_value());
            REQUIRE(database.status_of(*invalid) == asset_record_status::META_INVALID);
            write_committed_meta(plugins, "outside/model.ta", 1);
            const auto supplied = file_contents(plugins);
            const auto retried = database.add_file(OWNER);
            CONJURE_CHECK_ERROR(retried, assets_error::DUPLICATE_UUID);
            REQUIRE_FALSE(retried.has_value());
            const std::string message(retried.get_error().message());
            CHECK(message.find("outside/model.ta") != std::string::npos);
            CHECK(message.find("assets://copy.ta") != std::string::npos);
            CHECK(message.find("Keep both files and their .meta files") != std::string::npos);
            CHECK(message.find("restart the editor") != std::string::npos);
            CHECK(message.find("delete") == std::string::npos);
            CHECK(message.find("Delete") == std::string::npos);
            CHECK(database.find_by_path("assets://copy.ta") == test_id(1));
            CHECK(database.find_by_path(OWNER) == invalid);
            CHECK(file_contents(plugins) == supplied);
            CONJURE_CHECK_ERROR(
              database.add_file(OWNER, meta_policy::MATCH_REFUSED_UUID),
              core::error_code::ALREADY_EXISTS
            );
        }
        const auto supplied = file_contents(plugins);
        asset_database reopened(*fixture.fileSystem, fixture.importers, fixture.manager->types(), &fixture.jobs);
        mount(reopened);
        CONJURE_REQUIRE_OK(reopened.scan());
        CONJURE_REQUIRE_OK(reopened.import_stale(fixture.jobs));
        CHECK(reopened.find_by_path(OWNER) == test_id(1));
        const auto excluded = reopened.find_by_path("assets://copy.ta");
        REQUIRE(excluded.has_value());
        CHECK(reopened.status_of(*excluded) == asset_record_status::DUPLICATE_UUID);
        const auto blob = reopened.cache()->read(test_id(1));
        CONJURE_REQUIRE_OK(blob);
        CHECK(text_of(blob->payload) == "plugin");
        CHECK(file_contents(plugins) == supplied);
        const auto after = fixture.fileSystem->read_file("assets/copy.ta.meta");
        CONJURE_REQUIRE_OK(after);
        CHECK(*after == *before);
    }

    TEST_CASE("regression - #389 an edited copy and a plugin exchange their model and part without sharing bytes") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        core::vfs::memory_file_system project = {};
        core::vfs::memory_file_system plugins = {};
        core::vfs::memory_file_system absent = {};
        // These file systems have separate clocks. The first write to each has the same timestamp.
        CONJURE_REQUIRE_OK(project.write_file("assets/model.ta", bytes_of("sub Body\nedited")));
        CONJURE_REQUIRE_OK(plugins.write_file("outside/model.ta", bytes_of("sub Body\nplugin")));
        const auto copy = project.stat("assets/model.ta");
        const auto supplied = plugins.stat("outside/model.ta");
        CONJURE_REQUIRE_OK(copy);
        CONJURE_REQUIRE_OK(supplied);
        REQUIRE(copy->writeTimeNanoseconds == supplied->writeTimeNanoseconds);
        REQUIRE(copy->size == supplied->size);
        asset_meta meta = {};
        meta.id = test_id(1);
        meta.importerId = std::string(test_importer::ID);
        meta.importerVersion = 1;
        meta.subAssets = {sub_asset_entry{"Body", test_id(2)}};
        CONJURE_REQUIRE_OK(write_asset_meta(project, "assets/model.ta.meta", meta));
        CONJURE_REQUIRE_OK(write_asset_meta(plugins, "outside/model.ta.meta", meta));
        const auto projectBefore = file_contents(project);
        const auto pluginBefore = file_contents(plugins);

        const auto restart = [&](bool mounted) {
            asset_database database(*fixture.fileSystem, fixture.importers, fixture.manager->types(), &fixture.jobs);
            CONJURE_REQUIRE_OK(database.add_mount("assets", "assets", project, false));
            auto &modules = mounted ? plugins : absent;
            CONJURE_REQUIRE_OK(database.add_mount("modules", "", modules, false, [](std::string_view) {
                return meta_access::READ_ONLY;
            }));
            CONJURE_REQUIRE_OK(database.open(".conjure/cache", "test"));
            const auto scanned = database.scan();
            CONJURE_REQUIRE_OK(scanned);
            CHECK(scanned->hashed == 1);
            const std::string owner = mounted ? "modules://outside/model.ta" : "assets://model.ta";
            CHECK(database.find_by_path(owner) == test_id(1));
            CHECK(database.find_by_path(owner + "#Body") == test_id(2));
            const auto imported = database.import_stale(fixture.jobs);
            CONJURE_REQUIRE_OK(imported);
            CHECK(imported->sourcesImported == 1);
            CHECK(imported->sourcesFailed == 0);
            const cache_asset_source source(*database.cache(), database);
            const auto model = source.read(test_id(1));
            const auto body = source.read(test_id(2));
            CONJURE_REQUIRE_OK(model);
            CONJURE_REQUIRE_OK(body);
            CHECK(text_of(model->payload) == (mounted ? "plugin" : "edited"));
            CHECK(text_of(body->payload) == (mounted ? "Body:plugin" : "Body:edited"));
            CHECK(file_contents(project) == projectBefore);
            CHECK(file_contents(plugins) == pluginBefore);
        };
        restart(false);
        restart(true);
        restart(false);
        restart(true);
    }

    TEST_CASE("regression - #389 a failed plugin takeover cannot load a displaced model or its parts") {
        using operation = probe_file_system::operation;
        pipeline_fixture fixture(PROBED_DATABASE);
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        core::vfs::memory_file_system plugins = {};
        const auto open = [&](asset_database &database) {
            CONJURE_REQUIRE_OK(database.add_mount("assets", "assets"));
            CONJURE_REQUIRE_OK(database.add_mount("modules", "", plugins, false, [](std::string_view) {
                return meta_access::READ_ONLY;
            }));
            CONJURE_REQUIRE_OK(database.open(".conjure/cache", "test"));
        };
        const asset_id model = test_id(1);
        const asset_id body = test_id(2);
        const asset_id oldPart = test_id(3);
        const asset_id newPart = test_id(4);
        asset_meta meta = {};
        meta.id = model;
        meta.importerId = std::string(test_importer::ID);
        meta.importerVersion = 1;
        meta.subAssets = {sub_asset_entry{"Body", body}, sub_asset_entry{"Old", oldPart}};
        fixture.write_source("model.ta", "sub Body\nsub Old\nedited");
        CONJURE_REQUIRE_OK(write_asset_meta(*fixture.fileSystem, "assets/model.ta.meta", meta));
        {
            asset_database database(fixture.probe, fixture.importers, fixture.manager->types(), &fixture.jobs);
            open(database);
            CONJURE_REQUIRE_OK(database.scan());
            CONJURE_REQUIRE_OK(database.import_stale(fixture.jobs));
            REQUIRE(database.cache()->contains(model));
            REQUIRE(database.cache()->contains(body));
            REQUIRE(database.cache()->contains(oldPart));
            // A blob can exist even when the snapshot does not yet know a part.
            CONJURE_REQUIRE_OK(database.cache()->write(make_test_blob(newPart, "orphan")));
            CONJURE_REQUIRE_OK(database.cache()->write(make_test_blob(test_id(5), "unrelated")));
        }
        meta.subAssets.back() = sub_asset_entry{"New", newPart};
        CONJURE_REQUIRE_OK(plugins.write_file("outside/model.ta", bytes_of("fail")));
        CONJURE_REQUIRE_OK(write_asset_meta(plugins, "outside/model.ta.meta", meta));
        bool deferred = false;
        bool denied = false;
        SUBCASE("immediate import") {}
        SUBCASE("deferred import") {
            deferred = true;
        }
        SUBCASE("one cache removal is refused") {
            denied = true;
            fixture.probe.fail_call(operation::REMOVE, model.to_string(), 1);
        }
        fixture.probe.reset_counts();
        {
            asset_database database(fixture.probe, fixture.importers, fixture.manager->types(), &fixture.jobs);
            open(database);
            CONJURE_REQUIRE_OK(database.scan());
            REQUIRE(database.find_by_path("modules://outside/model.ta") == model);
            const cache_asset_source source(*database.cache(), database);
            for (const asset_id &id : std::array{model, body, oldPart, newPart}) {
                CHECK(fixture.probe.count(operation::REMOVE, id.to_string()) == 1);
                if (!denied || id != model) {
                    CHECK_FALSE(database.cache()->contains(id));
                }
            }
            const auto warnings = logs.messages(core::log_level::WARN);
            const auto removal_warning = [](const std::string &message) {
                return message.find("remove blob") != std::string::npos;
            };
            CHECK(std::count_if(warnings.begin(), warnings.end(), removal_warning) == (denied ? 1 : 0));
            CHECK(database.cache()->contains(test_id(5)));
            if (deferred) {
                database.defer_stale_imports();
                CONJURE_CHECK_ERROR(source.read(model), assets_error::CACHE_MISS);
                CONJURE_CHECK_ERROR(source.read(body), assets_error::CACHE_MISS);
            }
            const auto failed = deferred ? database.import_deferred_for(std::array{model}, fixture.jobs)
                                         : database.import_stale(fixture.jobs);
            CONJURE_REQUIRE_OK(failed);
            CHECK(failed->sourcesFailed == 1);
            if (!denied) {
                CONJURE_CHECK_ERROR(source.read(model), assets_error::CACHE_MISS);
            }
            CONJURE_CHECK_ERROR(source.read(body), assets_error::CACHE_MISS);
            CONJURE_CHECK_ERROR(source.read(newPart), assets_error::CACHE_MISS);
        }
        asset_database reopened(fixture.probe, fixture.importers, fixture.manager->types(), &fixture.jobs);
        open(reopened);
        CONJURE_REQUIRE_OK(reopened.scan());
        const cache_asset_source source(*reopened.cache(), reopened);
        if (!denied) {
            CONJURE_CHECK_ERROR(source.read(model), assets_error::CACHE_MISS);
        }
        CONJURE_CHECK_ERROR(source.read(body), assets_error::CACHE_MISS);
        CONJURE_REQUIRE_OK(plugins.write_file("outside/model.ta", bytes_of("sub Body\nsub New\nplugin")));
        const auto repaired = reopened.import(std::array{model}, fixture.jobs);
        CONJURE_REQUIRE_OK(repaired);
        REQUIRE(repaired->sourcesImported == 1);
        const auto check_plugin = [&]() {
            const auto primary = source.read(model);
            const auto common = source.read(body);
            const auto added = source.read(newPart);
            CONJURE_REQUIRE_OK(primary);
            CONJURE_REQUIRE_OK(common);
            CONJURE_REQUIRE_OK(added);
            CHECK(text_of(primary->payload) == "plugin");
            CHECK(text_of(common->payload) == "Body:plugin");
            CHECK(text_of(added->payload) == "New:plugin");
        };
        check_plugin();

        // A later failure by the same owner keeps that owner's last good import.
        CONJURE_REQUIRE_OK(plugins.write_file("outside/model.ta", bytes_of("fail")));
        CONJURE_REQUIRE_OK(reopened.scan());
        const auto failed = reopened.import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(failed);
        CHECK(failed->sourcesFailed == 1);
        check_plugin();
    }

    TEST_CASE("regression - #389 the first import completes a linked model's newly created sidecar") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        core::vfs::memory_file_system plugins = {};
        asset_database database(*fixture.fileSystem, fixture.importers, fixture.manager->types(), &fixture.jobs);
        CONJURE_REQUIRE_OK(database.add_mount("modules", "", plugins, false, [](std::string_view) {
            return meta_access::CREATE_MISSING;
        }));
        CONJURE_REQUIRE_OK(database.open(".conjure/cache", "test"));
        CONJURE_REQUIRE_OK(plugins.write_file("linked/model.ta", bytes_of("sub Body\nmodel")));
        SUBCASE("a scan creates the sidecar") {
            CONJURE_REQUIRE_OK(database.scan());
        }
        SUBCASE("an explicit registration creates the sidecar") {
            CONJURE_REQUIRE_OK(database.add_file("modules://linked/model.ta"));
        }
        CONJURE_REQUIRE_OK(database.import_stale(fixture.jobs));
        const auto body = database.find_by_path("modules://linked/model.ta#Body");
        REQUIRE(body.has_value());
        const auto saved = read_asset_meta(plugins, "linked/model.ta.meta");
        CONJURE_REQUIRE_OK(saved);
        REQUIRE(saved->subAssets.size() == 1);
        CHECK(saved->subAssets.front().id == *body);
        const auto before = file_contents(plugins);
        CONJURE_REQUIRE_OK(database.scan());
        CONJURE_REQUIRE_OK(database.import_stale(fixture.jobs));
        CHECK(file_contents(plugins) == before);
    }

    TEST_CASE("regression - #389 a linked sidecar edited before a deferred import is left alone") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        core::vfs::memory_file_system plugins = {};
        asset_database database(*fixture.fileSystem, fixture.importers, fixture.manager->types(), &fixture.jobs);
        CONJURE_REQUIRE_OK(database.add_mount("modules", "", plugins, false, [](std::string_view) {
            return meta_access::CREATE_MISSING;
        }));
        CONJURE_REQUIRE_OK(database.open(".conjure/cache", "test"));
        CONJURE_REQUIRE_OK(plugins.write_file("linked/model.ta", bytes_of("sub Body\nmodel")));
        CONJURE_REQUIRE_OK(database.scan());
        database.defer_stale_imports();
        auto meta = read_asset_meta(plugins, "linked/model.ta.meta");
        CONJURE_REQUIRE_OK(meta);
        meta->subAssets = {sub_asset_entry{"Arm", test_id(3)}};
        CONJURE_REQUIRE_OK(write_asset_meta(plugins, "linked/model.ta.meta", *meta));
        const auto before = file_contents(plugins);
        const auto imported = database.import_deferred({}, fixture.jobs);
        CONJURE_REQUIRE_OK(imported);
        CHECK(imported->sourcesImported == 1);
        CHECK(imported->sourcesFailed == 0);
        CHECK(database.find_by_path("modules://linked/model.ta") == meta->id);
        const auto body = database.find_by_path("modules://linked/model.ta#Body");
        REQUIRE(body.has_value());
        CHECK(*body != test_id(3));
        const auto blob = database.cache()->read(*body);
        CONJURE_REQUIRE_OK(blob);
        CHECK(text_of(blob->payload) == "Body:model");
        CHECK(file_contents(plugins) == before);
    }

    TEST_CASE("regression - #389 a linked model gets durable part ids after its first import failed") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        core::vfs::memory_file_system plugins = {};
        const auto open = [&](asset_database &database) {
            CONJURE_REQUIRE_OK(database.add_mount("modules", "", plugins, false, [](std::string_view) {
                return meta_access::CREATE_MISSING;
            }));
            CONJURE_REQUIRE_OK(database.open(".conjure/cache", "test"));
        };
        CONJURE_REQUIRE_OK(plugins.write_file("linked/model.ta", bytes_of("fail")));
        asset_id body = {};
        {
            asset_database database(*fixture.fileSystem, fixture.importers, fixture.manager->types(), &fixture.jobs);
            open(database);
            CONJURE_REQUIRE_OK(database.scan());
            const auto initial = read_asset_meta(plugins, "linked/model.ta.meta");
            CONJURE_REQUIRE_OK(initial);
            const auto failed = database.import_stale(fixture.jobs);
            CONJURE_REQUIRE_OK(failed);
            REQUIRE(failed->sourcesFailed == 1);
            CONJURE_REQUIRE_OK(plugins.write_file("linked/model.ta", bytes_of("sub Body\nmodel")));
            const auto retried = database.import(std::array{initial->id}, fixture.jobs);
            CONJURE_REQUIRE_OK(retried);
            REQUIRE(retried->sourcesImported == 1);
            const auto found = database.find_by_path("modules://linked/model.ta#Body");
            REQUIRE(found.has_value());
            body = *found;
            const auto saved = read_asset_meta(plugins, "linked/model.ta.meta");
            CONJURE_REQUIRE_OK(saved);
            CHECK(saved->id == initial->id);
            REQUIRE(saved->subAssets.size() == 1);
            CHECK(saved->subAssets.front().id == body);
        }
        const auto before = file_contents(plugins);
        asset_database reopened(*fixture.fileSystem, fixture.importers, fixture.manager->types(), &fixture.jobs);
        open(reopened);
        CONJURE_REQUIRE_OK(reopened.scan());
        CHECK(reopened.find_by_path("modules://linked/model.ta#Body") == body);
        CHECK(reopened.stale_ids().empty());
        const auto blob = reopened.cache()->read(body);
        CONJURE_REQUIRE_OK(blob);
        CHECK(text_of(blob->payload) == "Body:model");
        CHECK(file_contents(plugins) == before);
    }

    TEST_CASE("regression - #389 moving a model to a linked plugin cannot fill in an existing sidecar") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        core::vfs::memory_file_system plugins = {};
        asset_database database(*fixture.fileSystem, fixture.importers, fixture.manager->types(), &fixture.jobs);
        CONJURE_REQUIRE_OK(database.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(database.add_mount("modules", "", plugins, false, [](std::string_view) {
            return meta_access::CREATE_MISSING;
        }));
        CONJURE_REQUIRE_OK(database.open(".conjure/cache", "test"));
        fixture.write_source("model.ta", "sub Body\nmodel");
        write_committed_meta(*fixture.fileSystem, "assets/model.ta", 1);
        CONJURE_REQUIRE_OK(database.scan());
        CONJURE_REQUIRE_OK(database.import_stale(fixture.jobs));
        const auto body = database.find_by_path("assets://model.ta#Body");
        REQUIRE(body.has_value());
        CONJURE_REQUIRE_OK(fixture.fileSystem->remove("assets/model.ta"));
        CONJURE_REQUIRE_OK(plugins.write_file("linked/model.ta", bytes_of("sub Body\nmodel")));
        bool complete = false;
        SUBCASE("the destination already has the whole table") {
            complete = true;
            const auto saved = read_asset_meta(*fixture.fileSystem, "assets/model.ta.meta");
            CONJURE_REQUIRE_OK(saved);
            CONJURE_REQUIRE_OK(write_asset_meta(plugins, "linked/model.ta.meta", *saved));
        }
        SUBCASE("the destination is missing a part") {
            write_committed_meta(plugins, "linked/model.ta", 1);
        }
        const auto before = file_contents(plugins);
        const auto stamp = plugins.stat("linked/model.ta.meta");
        CONJURE_REQUIRE_OK(stamp);
        const auto added = database.add_file("modules://linked/model.ta");
        CONJURE_REQUIRE_OK(added);
        CHECK(*added == test_id(1));
        CHECK(database.find_by_path("modules://linked/model.ta#Body") == body);
        CHECK_FALSE(database.find_by_path("assets://model.ta").has_value());
        const auto after = read_asset_meta(plugins, "linked/model.ta.meta");
        CONJURE_REQUIRE_OK(after);
        CHECK(after->subAssets.empty() == !complete);
        CHECK(file_contents(plugins) == before);
        const auto current = plugins.stat("linked/model.ta.meta");
        CONJURE_REQUIRE_OK(current);
        CHECK(current->writeTimeNanoseconds == stamp->writeTimeNanoseconds);
    }

    TEST_CASE("regression - #389 a new part id at import belongs to the external plugin first") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        core::vfs::memory_file_system plugins = {};
        asset_database database(*fixture.fileSystem, fixture.importers, fixture.manager->types(), &fixture.jobs);
        CONJURE_REQUIRE_OK(database.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(database.add_mount("modules", "", plugins, false, [](std::string_view path) {
            return path.starts_with("outside/") ? meta_access::READ_ONLY : meta_access::WRITABLE;
        }));
        CONJURE_REQUIRE_OK(database.open(".conjure/cache", "test"));
        fixture.write_source("a.ta", "sub Body\nproject");
        write_committed_meta(*fixture.fileSystem, "assets/a.ta", 3);
        CONJURE_REQUIRE_OK(plugins.write_file("outside/model.ta", bytes_of("sub Body\nplugin")));
        write_committed_meta(plugins, "outside/model.ta", 1);
        CONJURE_REQUIRE_OK(database.scan());
        asset_meta meta = {};
        meta.id = test_id(1);
        meta.importerId = std::string(test_importer::ID);
        meta.importerVersion = 1;
        meta.subAssets = {sub_asset_entry{"Body", test_id(2)}};
        CONJURE_REQUIRE_OK(write_asset_meta(plugins, "outside/model.ta.meta", meta));
        meta.id = test_id(3);
        CONJURE_REQUIRE_OK(write_asset_meta(*fixture.fileSystem, "assets/a.ta.meta", meta));
        const auto imported = database.import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(imported);
        REQUIRE(imported->failures.size() == 1);
        CHECK(imported->failures.front().id == test_id(3));
        CHECK(imported->failures.front().message.find("modules://outside/model.ta#Body") != std::string::npos);
        CHECK(database.find_by_path("modules://outside/model.ta#Body") == test_id(2));
        CHECK(text_of(database.cache()->read(test_id(2)).value().payload) == "Body:plugin");
    }

    TEST_CASE("asset_database - between two sources of one import a read-only mount's keeps a new sub-asset uuid") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        core::vfs::memory_file_system content = {};
        asset_database database(*fixture.fileSystem, fixture.importers, fixture.manager->types(), &fixture.jobs);
        // The writable mount is the first mount and its path the first by name: neither decides.
        CONJURE_REQUIRE_OK(database.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(database.add_mount("engine", "", content, true));
        CONJURE_REQUIRE_OK(database.open(".conjure/cache", "test"));
        fixture.write_source("a.ta", "sub Body\nproject");
        CONJURE_REQUIRE_OK(content.write_file("z.ta", bytes_of("sub Body\nengine")));
        asset_meta committed = {};
        committed.id = test_id(1);
        committed.importerId = std::string(test_importer::ID);
        committed.importerVersion = 1;
        committed.subAssets = {sub_asset_entry{"Body", test_id(2)}};
        CONJURE_REQUIRE_OK(write_asset_meta(content, "z.ta.meta", committed));
        CONJURE_REQUIRE_OK(database.scan());
        CONJURE_REQUIRE_OK(database.import_stale(fixture.jobs));
        const asset_id project = database.find_by_path("assets://a.ta").value();
        REQUIRE(database.stale_ids().empty());

        // Both metas get an entry for a sub-asset neither source produced yet, under one uuid. Then both sources
        // produce it, and one import takes both, with the project's source named first.
        const asset_id shared = test_id(78);
        committed.subAssets.push_back(sub_asset_entry{"Head", shared});
        CONJURE_REQUIRE_OK(write_asset_meta(content, "z.ta.meta", committed));
        asset_meta projectMeta = read_asset_meta(*fixture.fileSystem, "assets/a.ta.meta").value();
        projectMeta.subAssets.push_back(sub_asset_entry{"Head", shared});
        CONJURE_REQUIRE_OK(write_asset_meta(*fixture.fileSystem, "assets/a.ta.meta", projectMeta));
        fixture.write_source("a.ta", "sub Body\nsub Head\nproject");
        CONJURE_REQUIRE_OK(content.write_file("z.ta", bytes_of("sub Body\nsub Head\nengine")));
        const std::vector<asset_id> ids = {project, test_id(1)};
        core::result<import_report> report = database.import(ids, fixture.jobs);
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().sourcesImported == 1);
        CHECK(database.find_by_path("engine://z.ta#Head") == std::optional<asset_id>(shared));
        CHECK_FALSE(database.find_by_path("assets://a.ta#Head").has_value());
        CHECK(text_of(database.cache()->read(shared).value().payload) == "Head:engine");
        REQUIRE(report.value().failures.size() == 1);
        CHECK(report.value().failures[0].id == project);
        CHECK(report.value().failures[0].message.find("engine://z.ta#Head") != std::string::npos);
    }

    TEST_CASE("asset_database - add_file gives no record to a sub-asset whose uuid the same meta already uses") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        asset_meta meta = {};
        meta.id = test_id(70);
        meta.importerId = std::string(test_importer::ID);
        meta.importerVersion = 1;
        std::string_view owner = {};

        SUBCASE("two sub-assets share one uuid") {
            meta.subAssets = {sub_asset_entry{"Body", test_id(80)}, sub_asset_entry{"Head", test_id(80)}};
            owner = "assets://robot.ta#Head duplicates uuid 10000000-0000-0050";
        }
        SUBCASE("a sub-asset has the uuid of the asset itself") {
            meta.subAssets = {sub_asset_entry{"Body", test_id(80)}, sub_asset_entry{"Head", test_id(70)}};
            owner = "assets://robot.ta#Head duplicates uuid 10000000-0000-0046";
        }
        fixture.write_source("robot.ta", "sub Body\nsub Head\nrobot");
        CONJURE_REQUIRE_OK(write_asset_meta(*fixture.fileSystem, "assets/robot.ta.meta", meta));
        core::result<asset_id> added = fixture.database->add_file("assets://robot.ta");
        CONJURE_REQUIRE_OK(added);
        CHECK(added.value() == test_id(70));

        // The first use of a uuid keeps it: the asset, and the first sub-asset of the meta.
        CHECK(fixture.database->record_count() == 2);
        CHECK(fixture.database->find_by_path("assets://robot.ta#Body") == std::optional<asset_id>(test_id(80)));
        CHECK_FALSE(fixture.database->find_by_path("assets://robot.ta#Head").has_value());
        CHECK(fixture.database->find_by_path("assets://robot.ta") == std::optional<asset_id>(test_id(70)));
        CHECK(logs.contains(core::log_level::WARN, owner));
        CHECK(logs.contains(core::log_level::WARN, "; excluded"));
    }

    TEST_CASE("asset_database - a changed type version is noticed by the next single-asset edit") {
        pipeline_fixture fixture = {};
        fixture.write_source("a.ta", "A");
        fixture.write_source("b.ta", "B");
        fixture.scan_and_import();
        const asset_id first = fixture.id_of("a.ta");
        const asset_id second = fixture.id_of("b.ta");
        REQUIRE(fixture.database->stale_ids().empty());

        // A module brings a newer version of the type and nothing scans: the next edit of one asset still finds
        // every cached file of that type out of date, the edited asset's and the others'. All three test types
        // are registered again in the order they had, so that the version is the only thing that changed (the
        // order of the types is part of what the database compares).
        asset_type_registry &types = fixture.manager->types();
        CONJURE_REQUIRE_OK(types.unregister_type(asset_type_traits<test_asset>::id()));
        CONJURE_REQUIRE_OK(types.unregister_type(asset_type_traits<other_asset>::id()));
        CONJURE_REQUIRE_OK(types.unregister_type(asset_type_traits<counted_asset>::id()));
        CONJURE_REQUIRE_OK(types.register_type(make_asset_type_desc<test_asset>(std::make_unique<test_loader>(), 2)));
        CONJURE_REQUIRE_OK(types.register_type(make_asset_type_desc<other_asset>(std::make_unique<other_loader>(), 1)));
        CONJURE_REQUIRE_OK(
          types.register_type(make_asset_type_desc<counted_asset>(std::make_unique<counted_loader>(), 1))
        );
        const asset_meta unchanged = fixture.database->read_meta(first).value();
        CONJURE_REQUIRE_OK(fixture.database->write_meta(first, unchanged));
        CHECK(fixture.database->stale_ids() == std::vector<asset_id>{first, second});
    }

    TEST_CASE("asset_database - releasing a snapshot hold that was never taken asserts") {
        pipeline_fixture fixture = {};
        CONJURE_CHECK_ASSERTS((void)fixture.database->release_snapshot());
        // A matched pair still works afterwards.
        fixture.database->hold_snapshot();
        CONJURE_REQUIRE_OK(fixture.database->release_snapshot());
    }

    TEST_CASE("regression - A9-4 deleting an added copy keeps the original's sub-asset blob") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        fixture.write_source("robot.ta", "sub Body\nrobot");
        fixture.scan_and_import();
        const asset_id robot = fixture.id_of("robot.ta");
        const asset_id body = fixture.database->find_by_path("assets://robot.ta#Body").value();
        const u64 payloadBefore = fixture.database->find(body)->payloadHash;

        // The model and its meta copied while the editor runs, and only the top uuid changed by hand.
        asset_meta copied = fixture.database->read_meta(robot).value();
        copied.id = test_id(77);
        fixture.write_source("robot2.ta", "sub Body\nsecond robot");
        CONJURE_REQUIRE_OK(write_asset_meta(*fixture.fileSystem, "assets/robot2.ta.meta", copied));
        core::result<asset_id> added = fixture.database->add_file("assets://robot2.ta");
        CONJURE_REQUIRE_OK(added);
        const asset_id copy = added.value();

        // The copy gets its own record, and none under the uuid that belongs to the original's sub-asset.
        CHECK(fixture.database->record_count() == 3);
        CHECK_FALSE(fixture.database->find_by_path("assets://robot2.ta#Body").has_value());
        CHECK(fixture.database->find(body)->parentId == robot);
        CHECK(logs.contains(core::log_level::WARN, "assets://robot.ta#Body"));

        SUBCASE("deleted at once") {}
        SUBCASE("deleted after its import was refused") {
            core::result<import_report> report = fixture.database->import(std::vector<asset_id>{copy}, fixture.jobs);
            CONJURE_REQUIRE_OK(report);
            CHECK(report.value().sourcesFailed == 1);
            CHECK(report.value().sourcesImported == 0);
        }
        CONJURE_REQUIRE_OK(fixture.database->delete_asset(copy));

        REQUIRE(fixture.cache().contains(body));
        CHECK(text_of(fixture.cache().read(body).value().payload) == "Body:robot");
        CHECK(fixture.database->find_by_path("assets://robot.ta#Body") == body);
        const std::optional<asset_record> bodyAfter = fixture.database->find(body);
        REQUIRE(bodyAfter.has_value());
        CHECK(bodyAfter->parentId == robot);
        CHECK(bodyAfter->relativePath == "robot.ta");
        CHECK(bodyAfter->payloadHash == payloadBefore);
        CHECK(fixture.database->record_count() == 2);
    }

    TEST_CASE("regression - a mount whose root holds the cache does not register cache files as sources") {
        // What the engine builds for an assets folder outside the project: the folder is the whole file system,
        // mounted as "", and the cache lies inside it.
        pipeline_fixture fixture = {};   // lends its importers, asset types and jobs
        core::vfs::memory_file_system outside = {};
        asset_database database(outside, fixture.importers, fixture.manager->types(), &fixture.jobs);
        CONJURE_REQUIRE_OK(database.add_mount("assets", ""));
        CONJURE_REQUIRE_OK(database.open(".conjure/cache", "test"));
        CONJURE_REQUIRE_OK(outside.write_file("hero.ta", bytes_of("hero")));

        core::result<scan_report> first = database.scan();
        CONJURE_REQUIRE_OK(first);
        CHECK(first.value().filesScanned == 1);
        CONJURE_REQUIRE_OK(database.import_stale(fixture.jobs));
        REQUIRE(database.record_count() == 1);
        const std::optional<asset_id> hero = database.find_by_path("assets://hero.ta");
        REQUIRE(hero.has_value());
        // The cache now holds the snapshot, the import log and a blob, all under the mount's root.
        REQUIRE(outside.exists(".conjure/cache/db.bin"));
        REQUIRE(outside.exists(".conjure/cache/import_log.txt"));

        const auto metas_in_cache = [&outside]() {
            usize metas = 0;
            CONJURE_REQUIRE_OK(outside.enumerate(
              ".conjure",
              core::vfs::enumerate_flags::RECURSIVE | core::vfs::enumerate_flags::FILES,
              [&metas](std::string_view path, const core::vfs::file_stat &) {
                  metas += core::str::ends_with(path, ".meta") ? 1u : 0u;
              }
            ));
            return metas;
        };

        // The next start of the project scans again.
        core::result<scan_report> second = database.scan();
        CONJURE_REQUIRE_OK(second);
        CHECK(second.value().filesScanned == 1);
        CHECK(second.value().recordsAdded == 0);
        CHECK(second.value().metasCreated == 0);
        CHECK(second.value().missingImporters == 0);
        CHECK(database.record_count() == 1);
        CHECK(database.find_by_path("assets://.conjure/cache/db.bin") == std::nullopt);
        CHECK(metas_in_cache() == 0);
        CHECK(database.stale_ids().empty());

        // Nor is anything else in .conjure, which holds the editor's own files (F756).
        CONJURE_REQUIRE_OK(outside.write_file(".conjure/cachet/tile.ta", bytes_of("tile")));
        CONJURE_REQUIRE_OK(outside.write_file(".conjure/tree.ta", bytes_of("tree")));
        core::result<scan_report> third = database.scan();
        CONJURE_REQUIRE_OK(third);
        CHECK(third.value().filesScanned == 1);
        CHECK(database.find_by_path("assets://.conjure/cachet/tile.ta") == std::nullopt);
        CHECK(database.find_by_path("assets://.conjure/tree.ta") == std::nullopt);
        CHECK(database.find_by_path("assets://hero.ta") == hero);
    }

    TEST_CASE("regression - records of cache files that an older snapshot holds are dropped by the scan") {
        // A project that ran before the fix has such records in its snapshot. They are built here from the same files
        // in a folder with a name of the same length, which the bytes of the snapshot then lose.
        pipeline_fixture fixture = {};
        core::vfs::memory_file_system outside = {};
        CONJURE_REQUIRE_OK(outside.write_file("hero.ta", bytes_of("hero")));
        const auto write_cache_files = [&outside](const std::string &folder) {
            CONJURE_REQUIRE_OK(outside.write_file(folder + "/cache/test/blobs/ab/stray.ta", bytes_of("stray")));
            CONJURE_REQUIRE_OK(outside.write_file(folder + "/cache/import_log.txt", bytes_of("a log")));
        };
        write_cache_files("xconjure");
        asset_id hero = {};
        {
            asset_database before(outside, fixture.importers, fixture.manager->types(), &fixture.jobs);
            CONJURE_REQUIRE_OK(before.add_mount("assets", ""));
            CONJURE_REQUIRE_OK(before.open(".conjure/elsewhere", "test"));
            CONJURE_REQUIRE_OK(before.scan());
            CONJURE_REQUIRE_OK(before.import_stale(fixture.jobs));
            REQUIRE(before.record_count() == 3);
            const std::optional<asset_id> found = before.find_by_path("assets://hero.ta");
            REQUIRE(found.has_value());
            hero = *found;
        }
        core::result<std::vector<std::byte>> snapshot = outside.read_file(".conjure/elsewhere/db.bin");
        CONJURE_REQUIRE_OK(snapshot);
        CONJURE_REQUIRE_OK(outside.remove_all(".conjure/elsewhere"));
        CONJURE_REQUIRE_OK(outside.remove_all("xconjure"));
        write_cache_files(".conjure");
        std::string text = text_of(snapshot.value());
        usize renamed = 0;
        for (usize at = text.find("xconjure"); at != std::string::npos; at = text.find("xconjure", at)) {
            text[at] = '.';
            ++renamed;
        }
        REQUIRE(renamed == 2);
        CONJURE_REQUIRE_OK(outside.write_file(".conjure/cache/db.bin", bytes_of(text)));

        asset_database database(outside, fixture.importers, fixture.manager->types(), &fixture.jobs);
        CONJURE_REQUIRE_OK(database.add_mount("assets", ""));
        CONJURE_REQUIRE_OK(database.open(".conjure/cache", "test"));
        REQUIRE(database.record_count() == 3);   // the snapshot was used

        core::result<scan_report> scanned = database.scan();
        CONJURE_REQUIRE_OK(scanned);
        CHECK(scanned.value().filesScanned == 1);
        CHECK(database.record_count() == 1);
        CHECK(database.find_by_path("assets://hero.ta") == std::optional<asset_id>(hero));
        CHECK(database.find_by_path("assets://.conjure/cache/test/blobs/ab/stray.ta") == std::nullopt);
        CHECK(database.find_by_path("assets://.conjure/cache/import_log.txt") == std::nullopt);
        for (const asset_record &record : database.records()) {
            CHECK(record.status != asset_record_status::MISSING_SOURCE);   // dropped, not kept as missing
        }

        // The snapshot the scan wrote no longer holds them either.
        asset_database reopened(outside, fixture.importers, fixture.manager->types(), &fixture.jobs);
        CONJURE_REQUIRE_OK(reopened.add_mount("assets", ""));
        CONJURE_REQUIRE_OK(reopened.open(".conjure/cache", "test"));
        CHECK(reopened.record_count() == 1);
    }

    TEST_CASE("regression - F756 nothing in the folder .conjure at a mount's root is a source") {
        // An assets folder that is the project folder: beside the cache, .conjure holds the files of the undo
        // history and the ones the editor rescued, some of them sources with their metas.
        pipeline_fixture fixture = {};
        core::vfs::memory_file_system project = {};
        core::vfs::memory_file_system module = {};
        CONJURE_REQUIRE_OK(project.write_file("hero.ta", bytes_of("hero")));
        CONJURE_REQUIRE_OK(project.write_file(".conjure/recovered/2026-12-24/hero.ta", bytes_of("rescued")));
        CONJURE_REQUIRE_OK(project.write_file(".conjure/undo/s1-ab/1.ta", bytes_of("undone")));
        CONJURE_REQUIRE_OK(project.write_file("levels/.conjure/far.ta", bytes_of("not at the root")));
        CONJURE_REQUIRE_OK(project.write_file(".conjured/near.ta", bytes_of("another name")));
        CONJURE_REQUIRE_OK(module.write_file(".conjure/stray.ta", bytes_of("stray")));
        CONJURE_REQUIRE_OK(module.write_file("crate.ta", bytes_of("crate")));
        CONJURE_REQUIRE_OK(module.write_file("Library/cache/tile.ta", bytes_of("no cache of this database")));
        asset_database database(project, fixture.importers, fixture.manager->types(), &fixture.jobs);
        CONJURE_REQUIRE_OK(database.add_mount("assets", ""));
        CONJURE_REQUIRE_OK(database.add_mount("extra", "", module, false));
        CONJURE_REQUIRE_OK(database.open("Library/cache", "test"));

        core::result<scan_report> scanned = database.scan();
        CONJURE_REQUIRE_OK(scanned);
        CHECK(scanned.value().filesScanned == 5);
        for (const char *source : {
               "assets://hero.ta", "assets://levels/.conjure/far.ta", "assets://.conjured/near.ta", "extra://crate.ta",
               "extra://Library/cache/tile.ta",
             }) {
            CAPTURE(source);
            CHECK(database.find_by_path(source).has_value());
        }
        CHECK_FALSE(project.exists(".conjure/recovered/2026-12-24/hero.ta.meta"));
        CHECK_FALSE(project.exists(".conjure/undo/s1-ab/1.ta.meta"));
        CHECK_FALSE(module.exists(".conjure/stray.ta.meta"));

        CHECK(database.is_editor_path(".conjure"));
        CHECK(database.is_editor_path("./.Conjure//undo/s1-ab/1.ta"));
        CHECK(database.is_editor_path("Library/cache/db.bin"));
        CHECK_FALSE(database.is_editor_path("Library/tree.ta"));
        CHECK_FALSE(database.is_editor_path("levels/.conjure/far.ta"));
        CHECK_FALSE(database.is_editor_path(".conjured/near.ta"));
        CHECK_FALSE(database.is_editor_path(""));

        // No edit makes one of them a source.
        const std::optional<asset_id> hero = database.find_by_path("assets://hero.ta");
        REQUIRE(hero.has_value());
        CONJURE_CHECK_ERROR(
          database.add_file("assets://.conjure/undo/s1-ab/1.ta"),
          core::error_code::INVALID_ARGUMENT
        );
        CONJURE_CHECK_ERROR(
          database.create_asset("assets://.conjure/made.ta", test_importer::ID, bytes_of("made")),
          core::error_code::INVALID_ARGUMENT
        );
        CONJURE_CHECK_ERROR(
          database.move_asset(*hero, "assets://.conjure/hero.ta"),
          core::error_code::INVALID_ARGUMENT
        );
        CHECK(database.record_count() == 5);
        CHECK(project.exists("hero.ta"));
    }

    TEST_CASE("asset_database - a path inside the cache is not a source for any edit") {
        pipeline_fixture fixture = {};
        core::vfs::memory_file_system outside = {};
        core::vfs::memory_file_system other = {};
        asset_database database(outside, fixture.importers, fixture.manager->types(), &fixture.jobs);
        CONJURE_REQUIRE_OK(database.add_mount("assets", ""));
        CONJURE_REQUIRE_OK(database.add_mount("extra", "", other, false));
        CHECK_FALSE(database.is_cache_path(".conjure/cache/db.bin"));   // not open yet: no cache
        CONJURE_REQUIRE_OK(database.open(".conjure/cache", "test"));

        CHECK(database.is_cache_path(".conjure/cache"));
        CHECK(database.is_cache_path(".conjure/cache/db.bin"));
        CHECK(database.is_cache_path(".conjure/cache/test/blobs/ab/x.cab.meta"));
        CHECK(database.is_cache_path("./.conjure//cache/db.bin"));      // not normalized by the caller
        CHECK_FALSE(database.is_cache_path(".conjure/cachet/tile.ta"));
        CHECK_FALSE(database.is_cache_path(".conjure/cache.ta"));
        CHECK_FALSE(database.is_cache_path(".conjure"));
        CHECK_FALSE(database.is_cache_path("hero.ta"));
        CHECK_FALSE(database.is_cache_path(""));

        CONJURE_REQUIRE_OK(outside.write_file("hero.ta", bytes_of("hero")));
        CONJURE_REQUIRE_OK(outside.write_file(".conjure/cache/note.ta", bytes_of("note")));
        CONJURE_REQUIRE_OK(database.scan());
        const std::optional<asset_id> hero = database.find_by_path("assets://hero.ta");
        REQUIRE(hero.has_value());
        REQUIRE(database.record_count() == 1);

        CONJURE_CHECK_ERROR(
          database.add_file("assets://.conjure/cache/note.ta"),
          core::error_code::INVALID_ARGUMENT
        );
        CONJURE_CHECK_ERROR(
          database.create_asset("assets://.conjure/cache/made.ta", test_importer::ID, bytes_of("made")),
          core::error_code::INVALID_ARGUMENT
        );
        CONJURE_CHECK_ERROR(
          database.move_asset(*hero, "assets://.conjure/cache/hero.ta"),
          core::error_code::INVALID_ARGUMENT
        );
        CHECK(database.record_count() == 1);
        CHECK(database.find_by_path("assets://hero.ta") == hero);
        CHECK(outside.exists("hero.ta"));
        CHECK_FALSE(outside.exists(".conjure/cache/made.ta"));
        CHECK_FALSE(outside.exists(".conjure/cache/note.ta.meta"));

        // The folder .conjure at the root of a mount over another file system holds no sources either (F756).
        CONJURE_REQUIRE_OK(other.write_file(".conjure/cache/tile.ta", bytes_of("tile")));
        CONJURE_CHECK_ERROR(
          database.add_file("extra://.conjure/cache/tile.ta"),
          core::error_code::INVALID_ARGUMENT
        );
        core::result<scan_report> scanned = database.scan();
        CONJURE_REQUIRE_OK(scanned);
        CHECK(scanned.value().filesScanned == 1);
        CHECK(database.find_by_path("extra://.conjure/cache/tile.ta") == std::nullopt);
    }

    TEST_CASE("probe_file_system - a forwarded call reaches the inner file system and is counted once") {
        using operation = probe_file_system::operation;
        core::vfs::memory_file_system inner = {};
        probe_file_system probe(inner);

        CONJURE_REQUIRE_OK(probe.write_file("cache/a.cab", bytes_of("one")));
        core::result<std::vector<std::byte>> stored = inner.read_file("cache/a.cab");
        CONJURE_REQUIRE_OK(stored);
        CHECK(text_of(stored.value()) == "one");
        CHECK(probe.count(operation::WRITE_FILE, ".cab") == 1);
        CHECK(probe.count(operation::WRITE_FILE, "cache/a") == 1);
        CHECK(probe.count(operation::WRITE_FILE, ".meta") == 0);
        CHECK(probe.count(operation::WRITE_FILE_ATOMIC, ".cab") == 0);

        // The calls without an operation go to the inner file system as they are: the base class would make a
        // stat of exists() and a read_file of read_text_file(), and the counts would drift.
        CHECK(probe.exists("cache/a.cab"));
        CONJURE_REQUIRE_OK(probe.stat("cache/a.cab"));
        core::result<std::string> text = probe.read_text_file("cache/a.cab");
        CONJURE_REQUIRE_OK(text);
        CHECK(text.value() == "one");
        CHECK(probe.count(operation::READ_FILE, "") == 0);
        CHECK_FALSE(probe.is_read_only());

        CONJURE_REQUIRE_OK(probe.read_file("cache/a.cab"));
        CONJURE_REQUIRE_OK(probe.open_read("cache/a.cab"));
        CONJURE_REQUIRE_OK(probe.write_file_atomic("cache/db.bin", bytes_of("index")));
        CHECK(probe.count(operation::READ_FILE, "a.cab") == 1);
        CHECK(probe.count(operation::OPEN_READ, "a.cab") == 1);
        CHECK(probe.count(operation::WRITE_FILE_ATOMIC, "db.bin") == 1);

        // A rename is counted under its destination.
        CONJURE_REQUIRE_OK(probe.rename("cache/a.cab", "cache/b.cab"));
        CHECK(probe.count(operation::RENAME, "b.cab") == 1);
        CHECK(probe.count(operation::RENAME, "a.cab") == 0);
        CHECK(inner.exists("cache/b.cab"));

        CONJURE_REQUIRE_OK(probe.remove("cache/b.cab"));
        CHECK(probe.count(operation::REMOVE, "b.cab") == 1);
        CHECK_FALSE(inner.exists("cache/b.cab"));

        probe.reset_counts();
        CHECK(probe.count(operation::WRITE_FILE, "") == 0);
        CHECK(probe.count(operation::RENAME, "") == 0);
    }

    TEST_CASE("probe_file_system - the reads of a file it opened are measured") {
        core::vfs::memory_file_system inner = {};
        probe_file_system probe(inner);
        CONJURE_REQUIRE_OK(inner.write_file("out/content.cpak", bytes_of("0123456789")));
        CONJURE_REQUIRE_OK(inner.write_file("out/other.bin", bytes_of("abc")));
        CHECK(probe.largest_read("content.cpak") == 0);

        core::result<std::unique_ptr<core::vfs::file>> opened = probe.open_read("out/content.cpak");
        CONJURE_REQUIRE_OK(opened);
        CHECK(opened.value()->size() == 10);
        std::array<std::byte, 6> buffer = {};
        core::result<usize> first = opened.value()->read_at(0, std::span<std::byte>(buffer).first(4));
        CONJURE_REQUIRE_OK(first);
        CHECK(first.value() == 4);
        CHECK(text_of(std::span<const std::byte>(buffer).first(4)) == "0123");
        // Asked for six, at the end of the file: what was asked for is what is measured.
        core::result<usize> second = opened.value()->read_at(8, buffer);
        CONJURE_REQUIRE_OK(second);
        CHECK(second.value() == 2);

        core::result<std::unique_ptr<core::vfs::file>> other = probe.open_read("out/other.bin");
        CONJURE_REQUIRE_OK(other);
        CONJURE_REQUIRE_OK(other.value()->read_at(0, std::span<std::byte>(buffer).first(3)));

        CHECK(probe.largest_read("content.cpak") == 6);
        CHECK(probe.bytes_read("content.cpak") == 10);
        CHECK(probe.largest_read("other.bin") == 3);
        CHECK(probe.bytes_read("out/") == 13);
        probe.reset_counts();
        CHECK(probe.largest_read("content.cpak") == 0);
        CHECK(probe.bytes_read("out/") == 0);
    }

    TEST_CASE("probe_file_system - the chosen call fails before the inner file system and the next one succeeds") {
        using operation = probe_file_system::operation;
        core::vfs::memory_file_system inner = {};
        probe_file_system probe(inner);
        const auto stored_text = [&inner](std::string_view path) {
            core::result<std::vector<std::byte>> stored = inner.read_file(path);
            CONJURE_REQUIRE_OK(stored);
            return text_of(stored.value());
        };

        probe.fail_call(operation::WRITE_FILE, ".cab", 2);
        CONJURE_REQUIRE_OK(probe.write_file("a.cab", bytes_of("first")));
        CONJURE_REQUIRE_OK(probe.write_file("a.meta", bytes_of("another path")));     // does not use the rule up
        CONJURE_REQUIRE_OK(probe.write_file_atomic("b.cab", bytes_of("another kind")));
        CONJURE_CHECK_ERROR(probe.write_file("a.cab", bytes_of("second")), core::error_code::IO_FAILURE);
        CHECK(stored_text("a.cab") == "first");

        // The rule has fired and is gone.
        CONJURE_REQUIRE_OK(probe.write_file("a.cab", bytes_of("third")));
        CHECK(stored_text("a.cab") == "third");
        CHECK(probe.count(operation::WRITE_FILE, ".cab") == 3);

        // A write that stops halfway fails the same way, but leaves the first half of its bytes: a disk that
        // filled up. The write after it is whole again.
        probe.fail_write_halfway("d.cab", 2);
        CONJURE_REQUIRE_OK(probe.write_file("d.cab", bytes_of("whole")));
        CONJURE_CHECK_ERROR(probe.write_file("d.cab", bytes_of("12345678")), core::error_code::IO_FAILURE);
        CHECK(stored_text("d.cab") == "1234");
        CONJURE_REQUIRE_OK(probe.write_file("d.cab", bytes_of("12345678")));
        CHECK(stored_text("d.cab") == "12345678");
        // It is the WRITE_FILE rule: a fail_call() for WRITE_FILE takes its place and leaves nothing.
        probe.fail_write_halfway("e.cab", 1);
        probe.fail_call(operation::WRITE_FILE, "e.cab", 1);
        CONJURE_CHECK_ERROR(probe.write_file("e.cab", bytes_of("12345678")), core::error_code::IO_FAILURE);
        CHECK_FALSE(inner.exists("e.cab"));

        // A rename is matched by its destination, and a rule that was cleared never fires.
        probe.fail_call(operation::RENAME, "c.cab", 1);
        CONJURE_CHECK_ERROR(probe.rename("a.cab", "c.cab"), core::error_code::IO_FAILURE);
        CHECK(inner.exists("a.cab"));
        CHECK_FALSE(inner.exists("c.cab"));
        probe.fail_call(operation::REMOVE, "a.cab", 1);
        probe.clear_failures();
        CONJURE_REQUIRE_OK(probe.remove("a.cab"));
        CHECK_FALSE(inner.exists("a.cab"));
    }

    TEST_CASE("regression - code sweep F299 add_file of a source moved with its meta keeps the uuid") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        fixture.write_source("robot.ta", "sub Body\nrobot");
        fixture.scan_and_import();
        const asset_id robot = fixture.id_of("robot.ta");
        const asset_id body = fixture.id_of("robot.ta#Body");

        // Moved in a file manager while the editor runs. The file at the new place carries the asset's meta
        // and the old place is empty, so it is the asset itself and not a copy.
        move_outside_editor(*fixture.fileSystem, "assets/robot.ta", "assets/moved/robot.ta");
        core::result<asset_id> added = fixture.database->add_file("assets://moved/robot.ta");
        CONJURE_REQUIRE_OK(added);
        CHECK(added.value() == robot);
        CHECK(fixture.database->find_by_path("assets://moved/robot.ta") == std::optional<asset_id>(robot));
        CHECK(fixture.database->find_by_path("assets://moved/robot.ta#Body") == std::optional<asset_id>(body));
        CHECK_FALSE(fixture.database->find_by_path("assets://robot.ta").has_value());
        CHECK_FALSE(fixture.database->find_by_path("assets://robot.ta#Body").has_value());
        CHECK(fixture.database->record_count() == 2);
        const std::optional<asset_record> record = fixture.database->find(robot);
        REQUIRE(record.has_value());
        CHECK(record->status == asset_record_status::OK);
        CHECK(record->relativePath == "moved/robot.ta");
        CHECK(fixture.database->status_of(body) == asset_record_status::OK);
        CHECK(logs.contains(core::log_level::INFO, "assets://robot.ta moved to assets://moved/robot.ta"));

        // The bytes and the settings are the same, so the cached files are still good: nothing is imported.
        CHECK(fixture.database->stale_ids().empty());
        core::result<import_report> imported = fixture.database->import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(imported);
        CHECK(imported.value().sourcesImported == 0);
        CHECK(text_of(fixture.cache().read(body).value().payload) == "Body:robot");

        // The move is in the snapshot: a restart finds the asset where it is.
        asset_database reopened(*fixture.fileSystem, fixture.importers, fixture.manager->types(), &fixture.jobs);
        CONJURE_REQUIRE_OK(reopened.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(reopened.add_mount("engine", "engine"));
        CONJURE_REQUIRE_OK(reopened.open(".conjure/cache", "test"));
        CHECK(reopened.find_by_path("assets://moved/robot.ta") == std::optional<asset_id>(robot));
        CHECK(reopened.find_by_path("assets://moved/robot.ta#Body") == std::optional<asset_id>(body));
    }

    TEST_CASE(
      "regression - code sweep F299 add_file after mark_source_missing re-points even while the old path answers"
    ) {
        pipeline_fixture fixture = {};
        fixture.write_source("a.ta", "one");
        fixture.scan_and_import();
        const asset_id id = fixture.id_of("a.ta");

        // A rename that changes only letter case, on a disk that ignores case: the old name still answers.
        // Both files exist here, which is the same to the database. While the record is in service the second
        // file is a copy; once hot reload has marked the old name removed, it is the asset.
        copy_outside_editor(*fixture.fileSystem, "assets/a.ta", "assets/A.ta");
        CONJURE_CHECK_ERROR(fixture.database->add_file("assets://A.ta"), assets_error::DUPLICATE_UUID);
        CONJURE_REQUIRE_OK(fixture.database->mark_source_missing(id));
        core::result<asset_id> added = fixture.database->add_file("assets://A.ta");
        CONJURE_REQUIRE_OK(added);
        CHECK(added.value() == id);
        CHECK(fixture.database->find_by_path("assets://A.ta") == std::optional<asset_id>(id));
        CHECK_FALSE(fixture.database->find_by_path("assets://a.ta").has_value());
        CHECK(fixture.database->status_of(id) == asset_record_status::OK);
        CHECK(fixture.database->stale_ids().empty());
    }

    TEST_CASE("asset_database - add_file of a copied source whose original exists is DUPLICATE_UUID") {
        pipeline_fixture fixture = {};
        fixture.write_source("robot.ta", "sub Body\nrobot");
        fixture.scan_and_import();
        const asset_id robot = fixture.id_of("robot.ta");

        copy_outside_editor(*fixture.fileSystem, "assets/robot.ta", "assets/copy/robot.ta");
        CONJURE_CHECK_ERROR(fixture.database->add_file("assets://copy/robot.ta"), assets_error::DUPLICATE_UUID);
        CHECK(fixture.database->find_by_path("assets://robot.ta") == std::optional<asset_id>(robot));
        CHECK_FALSE(fixture.database->find_by_path("assets://copy/robot.ta").has_value());
        CHECK(fixture.database->status_of(robot) == asset_record_status::OK);
        CHECK(fixture.database->record_count() == 2);
    }

    TEST_CASE("asset_database - add_file does not take over a sub-asset's uuid or an engine-mount record") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();

        SUBCASE("the uuid is a sub-asset's, and its source is gone") {
            fixture.write_source("robot.ta", "sub Body\nrobot");
            fixture.scan_and_import();
            const asset_id robot = fixture.id_of("robot.ta");
            const asset_id body = fixture.id_of("robot.ta#Body");
            CONJURE_REQUIRE_OK(fixture.fileSystem->remove("assets/robot.ta"));
            CONJURE_REQUIRE_OK(fixture.fileSystem->remove("assets/robot.ta.meta"));

            asset_meta meta = {};
            meta.id = body;
            meta.importerId = std::string(test_importer::ID);
            meta.importerVersion = 1;
            fixture.write_source("thief.ta", "thief");
            CONJURE_REQUIRE_OK(write_asset_meta(*fixture.fileSystem, "assets/thief.ta.meta", meta));
            CONJURE_CHECK_ERROR(fixture.database->add_file("assets://thief.ta"), assets_error::DUPLICATE_UUID);
            const std::optional<asset_record> record = fixture.database->find(body);
            REQUIRE(record.has_value());
            CHECK(record->parentId == robot);
            CHECK(record->relativePath == "robot.ta");
            CHECK_FALSE(fixture.database->find_by_path("assets://thief.ta").has_value());
        }
        SUBCASE("a read-only mount is on either side") {
            core::vfs::memory_file_system content = {};
            CONJURE_REQUIRE_OK(content.write_file("fonts/a.ta", bytes_of("engine font")));
            write_committed_meta(content, "fonts/a.ta", 1);
            fixture.write_source("props/b.ta", "project prop");
            write_committed_meta(*fixture.fileSystem, "assets/props/b.ta", 2);
            asset_database database(*fixture.fileSystem, fixture.importers, fixture.manager->types(), &fixture.jobs);
            CONJURE_REQUIRE_OK(database.add_mount("assets", "assets"));
            CONJURE_REQUIRE_OK(database.add_mount("engine", "", content, true));
            CONJURE_REQUIRE_OK(database.open(".conjure/cache", "test"));
            CONJURE_REQUIRE_OK(database.scan());
            REQUIRE(database.find_by_path("engine://fonts/a.ta") == std::optional<asset_id>(test_id(1)));
            REQUIRE(database.find_by_path("assets://props/b.ta") == std::optional<asset_id>(test_id(2)));

            // The engine's file is gone from its mount and a project file carries its uuid: the record of a
            // read-only mount is not the project's to move.
            CONJURE_REQUIRE_OK(content.remove("fonts/a.ta"));
            fixture.write_source("fonts/a.ta", "project font");
            write_committed_meta(*fixture.fileSystem, "assets/fonts/a.ta", 1);
            CONJURE_CHECK_ERROR(database.add_file("assets://fonts/a.ta"), assets_error::DUPLICATE_UUID);
            CHECK(database.find_by_path("engine://fonts/a.ta") == std::optional<asset_id>(test_id(1)));
            CHECK_FALSE(database.find_by_path("assets://fonts/a.ta").has_value());

            // The other way round: a project asset is gone and a file of the read-only mount carries its uuid.
            CONJURE_REQUIRE_OK(fixture.fileSystem->remove("assets/props/b.ta"));
            CONJURE_REQUIRE_OK(content.write_file("props/b.ta", bytes_of("engine prop")));
            write_committed_meta(content, "props/b.ta", 2);
            CONJURE_CHECK_ERROR(database.add_file("engine://props/b.ta"), assets_error::DUPLICATE_UUID);
            CHECK(database.find_by_path("assets://props/b.ta") == std::optional<asset_id>(test_id(2)));
            CHECK_FALSE(database.find_by_path("engine://props/b.ta").has_value());
        }
    }

    TEST_CASE("asset_database - a moved member of a dependency cycle stays CYCLIC_DEPENDENCY") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        fixture.write_source("a.ta", "a");
        fixture.write_source("b.ta", "b");
        fixture.scan_and_import();
        const asset_id a = fixture.id_of("a.ta");
        const asset_id b = fixture.id_of("b.ta");
        fixture.write_source("a.ta", "dep " + b.to_string() + "\na");
        fixture.write_source("b.ta", "dep " + a.to_string() + "\nb");
        fixture.scan_and_import();
        REQUIRE(fixture.database->status_of(a) == asset_record_status::CYCLIC_DEPENDENCY);
        REQUIRE(fixture.database->status_of(b) == asset_record_status::CYCLIC_DEPENDENCY);

        // The re-pointed record is in service again without an import, so the move itself has to keep a member
        // of a cycle from reading as OK, which would make it loadable.
        move_outside_editor(*fixture.fileSystem, "assets/a.ta", "assets/moved/a.ta");
        CONJURE_REQUIRE_OK(fixture.database->mark_source_missing(a));
        REQUIRE(fixture.database->status_of(a) == asset_record_status::MISSING_SOURCE);
        core::result<asset_id> added = fixture.database->add_file("assets://moved/a.ta");
        CONJURE_REQUIRE_OK(added);
        CHECK(added.value() == a);
        CHECK(fixture.database->find_by_path("assets://moved/a.ta") == std::optional<asset_id>(a));
        CHECK(fixture.database->status_of(a) == asset_record_status::CYCLIC_DEPENDENCY);
        CHECK(fixture.database->status_of(b) == asset_record_status::CYCLIC_DEPENDENCY);
    }

    TEST_CASE("regression - code sweep F299 a known copy does not become the asset when the original was moved") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        fixture.write_source("props/robot.ta", "sub Body\nrobot");
        fixture.scan_and_import();
        const asset_id robot = fixture.id_of("props/robot.ta");
        const asset_id body = fixture.id_of("props/robot.ta#Body");

        // A backup copy made with its meta, under a name that is asked before any other. The scan leaves it out,
        // and from then on the database knows it for a copy.
        copy_outside_editor(*fixture.fileSystem, "assets/props/robot.ta", "assets/bot.ta");
        CONJURE_REQUIRE_OK(fixture.database->scan());
        REQUIRE(fixture.database->find_by_path("assets://props/robot.ta") == std::optional<asset_id>(robot));
        std::optional<asset_id> copy = fixture.database->find_by_path("assets://bot.ta");
        REQUIRE(copy.has_value());
        REQUIRE(fixture.database->status_of(*copy) == std::optional(asset_record_status::DUPLICATE_UUID));

        // The original is moved with its meta (a pull, or a folder tidied up in a file manager). Two files
        // declare the uuid now and its old path is empty: the one that was the copy stays the copy.
        move_outside_editor(*fixture.fileSystem, "assets/props/robot.ta", "assets/stage/robot.ta");
        std::unique_ptr<asset_database> restarted = nullptr;
        asset_database *database = fixture.database.get();
        SUBCASE("found by a scan while the editor runs") {}
        SUBCASE("found at the next start") {
            restarted = std::make_unique<asset_database>(
              *fixture.fileSystem,
              fixture.importers,
              fixture.manager->types(),
              &fixture.jobs
            );
            CONJURE_REQUIRE_OK(restarted->add_mount("assets", "assets"));
            CONJURE_REQUIRE_OK(restarted->add_mount("engine", "engine"));
            CONJURE_REQUIRE_OK(restarted->open(".conjure/cache", "test"));
            database = restarted.get();
        }

        core::result<scan_report> report = database->scan();
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().duplicateUuids == 1);
        CHECK(database->find_by_path("assets://stage/robot.ta") == std::optional<asset_id>(robot));
        CHECK(database->find_by_path("assets://stage/robot.ta#Body") == std::optional<asset_id>(body));
        CHECK(database->status_of(robot) == std::optional(asset_record_status::OK));
        CHECK(database->status_of(body) == std::optional(asset_record_status::OK));
        CHECK_FALSE(database->find_by_path("assets://props/robot.ta").has_value());
        copy = database->find_by_path("assets://bot.ta");
        REQUIRE(copy.has_value());
        CHECK(*copy != robot);
        CHECK(database->status_of(*copy) == std::optional(asset_record_status::DUPLICATE_UUID));
        CHECK_FALSE(database->find_by_path("assets://bot.ta#Body").has_value());
        CHECK(logs.contains(core::log_level::WARN, "assets://bot.ta declares uuid"));
        CHECK(logs.contains(core::log_level::WARN, "already owned by assets://stage/robot.ta; excluded"));
        CHECK(database->stale_ids().empty());
    }

    TEST_CASE("asset_database - a copy that was left out takes the uuid at the next start when nothing else has it") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        fixture.write_source("robot.ta", "robot");
        fixture.scan_and_import();
        const asset_id robot = fixture.id_of("robot.ta");
        copy_outside_editor(*fixture.fileSystem, "assets/robot.ta", "assets/kept/robot.ta");
        CONJURE_REQUIRE_OK(fixture.database->scan());
        REQUIRE(fixture.database->record_count() == 2);

        // The original is deleted for good. The copy is the only file that declares the uuid: known as a copy
        // or not, it is the asset now.
        CONJURE_REQUIRE_OK(fixture.fileSystem->remove("assets/robot.ta"));
        CONJURE_REQUIRE_OK(fixture.fileSystem->remove("assets/robot.ta.meta"));
        asset_database restarted(*fixture.fileSystem, fixture.importers, fixture.manager->types(), &fixture.jobs);
        CONJURE_REQUIRE_OK(restarted.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(restarted.add_mount("engine", "engine"));
        CONJURE_REQUIRE_OK(restarted.open(".conjure/cache", "test"));
        core::result<scan_report> report = restarted.scan();
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().duplicateUuids == 0);
        CHECK(restarted.find_by_path("assets://kept/robot.ta") == std::optional<asset_id>(robot));
        CHECK(restarted.status_of(robot) == std::optional(asset_record_status::OK));
        CHECK(restarted.record_count() == 1);
    }

    TEST_CASE(
      "regression - code sweep F299 an asset moved while the editor was closed keeps its uuid when another file "
      "with a meta of its own is at its old path"
    ) {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        fixture.write_source("characters/robot.ta", "sub Body\nrobot");
        fixture.scan_and_import();
        const asset_id robot = fixture.id_of("characters/robot.ta");
        const asset_id body = fixture.id_of("characters/robot.ta#Body");
        const asset_record bodyBefore = fixture.database->find(body).value();

        // A pull moves the model with its meta, and brings another model, with a committed meta of its own, to
        // the path the first one had. No uuid is declared twice: the project on disk is in order.
        std::string movedTo = {};
        SUBCASE("to a path that is asked before the old one") {
            movedTo = "npc/robot.ta";
        }
        SUBCASE("to a path that is asked after the old one") {
            movedTo = "characters/retired/robot.ta";
        }
        move_outside_editor(*fixture.fileSystem, "assets/characters/robot.ta", "assets/" + movedTo);
        fixture.write_source("characters/robot.ta", "sub Arm\nanother robot");
        asset_meta committed = {};
        committed.id = test_id(40);
        committed.importerId = std::string(test_importer::ID);
        committed.importerVersion = 1;
        committed.subAssets.push_back(sub_asset_entry{"Arm", test_id(41)});
        CONJURE_REQUIRE_OK(write_asset_meta(*fixture.fileSystem, "assets/characters/robot.ta.meta", committed));

        asset_database restarted(*fixture.fileSystem, fixture.importers, fixture.manager->types(), &fixture.jobs);
        CONJURE_REQUIRE_OK(restarted.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(restarted.add_mount("engine", "engine"));
        CONJURE_REQUIRE_OK(restarted.open(".conjure/cache", "test"));
        core::result<scan_report> scanned = restarted.scan();
        CONJURE_REQUIRE_OK(scanned);
        CHECK(scanned.value().duplicateUuids == 0);

        // The moved model is the asset scenes refer to, with its mesh and its cached files as they were.
        CHECK(restarted.find_by_path("assets://" + movedTo) == std::optional<asset_id>(robot));
        CHECK(restarted.find_by_path("assets://" + movedTo + "#Body") == std::optional<asset_id>(body));
        CHECK(restarted.status_of(robot) == std::optional(asset_record_status::OK));
        const std::optional<asset_record> bodyAfter = restarted.find(body);
        REQUIRE(bodyAfter.has_value());
        CHECK(bodyAfter->parentId == robot);
        CHECK(bodyAfter->status == asset_record_status::OK);
        CHECK(bodyAfter->payloadHash == bodyBefore.payloadHash);
        CHECK_FALSE(restarted.is_stale(robot));

        // The file at the old path is a new asset under the uuid its own meta gives it. It takes nothing from
        // the model that was there: it is imported like any new file, and its sub-asset is its own.
        CHECK(restarted.find_by_path("assets://characters/robot.ta") == std::optional<asset_id>(test_id(40)));
        CHECK_FALSE(restarted.find_by_path("assets://characters/robot.ta#Body").has_value());
        CHECK(restarted.stale_ids() == std::vector<asset_id>{test_id(40)});
        core::result<import_report> imported = restarted.import_stale(fixture.jobs);
        CONJURE_REQUIRE_OK(imported);
        CHECK(imported.value().sourcesImported == 1);
        CHECK(imported.value().sourcesFailed == 0);
        CHECK(restarted.status_of(test_id(40)) == std::optional(asset_record_status::OK));
        CHECK(restarted.find_by_path("assets://characters/robot.ta#Arm") == std::optional<asset_id>(test_id(41)));
        CHECK(restarted.find(body)->parentId == robot);
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("asset_database - the refusal of a copy names the asset that has the uuid and what to do") {
        pipeline_fixture fixture = {};
        fixture.write_source("props/robot.ta", "robot");
        fixture.scan_and_import();
        const asset_id robot = fixture.id_of("props/robot.ta");

        copy_outside_editor(*fixture.fileSystem, "assets/props/robot.ta", "assets/copy/robot.ta");
        const core::result<asset_id> added = fixture.database->add_file("assets://copy/robot.ta");
        REQUIRE_FALSE(added.has_value());
        CONJURE_CHECK_ERROR(added, assets_error::DUPLICATE_UUID);
        const std::string message = added.get_error().message();
        CAPTURE(message);
        CHECK(message.find("assets/copy/robot.ta") != std::string::npos);
        CHECK(message.find(robot.to_string()) != std::string::npos);
        CHECK(message.find("which assets://props/robot.ta has") != std::string::npos);
        CHECK(message.find("delete its .meta") != std::string::npos);
    }

    TEST_CASE("regression - the refusal of a copy does not say to remove a file that nobody should remove") {
        pipeline_fixture fixture = {};
        core::vfs::file_system &files = *fixture.fileSystem;
        std::string holder = {};
        asset_meta meta = {};
        SUBCASE("the engine's own file, copied with its .meta to change it") {
            asset_database &database = *fixture.database;
            CONJURE_REQUIRE_OK(files.write_file("content/font.ta", bytes_of("font")));
            meta.id = test_id(77);
            meta.importerId = "conjure.test.text";
            CONJURE_REQUIRE_OK(write_asset_meta(files, "content/font.ta.meta", meta));
            CONJURE_REQUIRE_OK(database.add_mount("shipped", "content", files, true));
            CONJURE_REQUIRE_OK(database.scan());
            holder = "shipped://font.ta";
        }
        SUBCASE("another asset's source, one of whose sub-assets has the uuid") {
            fixture.write_source("robot.ta", "sub Body\nrobot");
            fixture.scan_and_import();
            const std::optional<asset_id> body = fixture.database->find_by_path("assets://robot.ta#Body");
            REQUIRE(body.has_value());
            meta.id = *body;
            meta.importerId = "conjure.test.text";
            holder = "assets://robot.ta#Body";
        }
        fixture.write_source("mine.ta", "mine");
        CONJURE_REQUIRE_OK(write_asset_meta(files, "assets/mine.ta.meta", meta));
        const core::result<asset_id> added = fixture.database->add_file("assets://mine.ta");
        CONJURE_CHECK_ERROR(added, assets_error::DUPLICATE_UUID);
        const std::string message = added.has_value() ? std::string() : std::string(added.get_error().message());
        CAPTURE(message);
        CHECK(message.find("which " + holder + " has") != std::string::npos);
        CHECK(message.find("Delete the .meta beside this file to make it an asset of its own") != std::string::npos);
        CHECK(message.find("remove the other file") == std::string::npos);
        CHECK(message.find("delete it,") == std::string::npos);

        // Doing that makes it one.
        CONJURE_REQUIRE_OK(files.remove("assets/mine.ta.meta"));
        CONJURE_CHECK_OK(fixture.database->add_file("assets://mine.ta"));
    }

    TEST_CASE("regression - a file is not said to be a copy to delete while another file has its asset's path") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        core::vfs::file_system &files = *fixture.fileSystem;
        fixture.write_source("t1.ta", "one");
        fixture.write_source("t2.ta", "two");
        fixture.scan_and_import();
        const asset_id two = fixture.id_of("t2.ta");
        move_outside_editor(files, "assets/t2.ta", "assets/t3.ta");

        SUBCASE("numbered files are shifted by one") {
            move_outside_editor(files, "assets/t1.ta", "assets/t2.ta");
        }
        SUBCASE("a file whose meta cannot be read has the path") {
            fixture.write_source("t2.ta", "another");
            CONJURE_REQUIRE_OK(files.write_file("assets/t2.ta.meta", bytes_of("<<<<<<< ours\n")));
        }
        SUBCASE("a file without a meta has the path") {
            fixture.write_source("t2.ta", "another");
        }
        // t3.ta is all there is of the second asset. Deleting it, or its meta, would lose the asset.
        const core::result<asset_id> added = fixture.database->add_file("assets://t3.ta");
        CONJURE_CHECK_ERROR(added, assets_error::DUPLICATE_UUID);
        const std::string message = added.get_error().message();
        CAPTURE(message);
        CHECK(message.find("assets/t3.ta") != std::string::npos);
        CHECK(message.find(two.to_string()) != std::string::npos);
        CHECK(message.find("elete") == std::string::npos);
        CHECK(message.find("Keep both files") != std::string::npos);
        CHECK(message.find("restart the editor") != std::string::npos);
    }

    TEST_CASE("regression - one file under two spellings is not said to be a copy to delete") {
        // The editor starts while the .meta holds the markers of a merge conflict, the .meta is repaired, and the
        // file is renamed in letter case only. On a disk that ignores case both names answer then, which two
        // files stand in for here.
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        core::vfs::file_system &files = *fixture.fileSystem;
        fixture.write_source("robot.ta", "robot");
        fixture.scan_and_import();
        const core::result<std::vector<std::byte>> meta = files.read_file("assets/robot.ta.meta");
        CONJURE_REQUIRE_OK(meta);
        CONJURE_REQUIRE_OK(files.write_file("assets/robot.ta.meta", bytes_of("<<<<<<< ours\n")));
        CONJURE_REQUIRE_OK(fixture.database->scan());
        CONJURE_REQUIRE_OK(files.write_file("assets/robot.ta.meta", meta.value()));
        copy_outside_editor(files, "assets/robot.ta", "assets/Robot.ta");
        const core::result<asset_id> added = fixture.database->add_file("assets://Robot.ta");
        CONJURE_CHECK_ERROR(added, assets_error::DUPLICATE_UUID);
        const std::string message = added.get_error().message();
        CAPTURE(message);
        CHECK(message.find("elete") == std::string::npos);
        CHECK(message.find("Keep both files") != std::string::npos);
        CHECK(message.find("restart the editor") != std::string::npos);
    }

    TEST_CASE("regression - a folder whose name is not portable is the one to rename") {
        conjure::testing::log_capture logs = {};
        pipeline_fixture fixture(PROBED_DATABASE);
        fixture.write_source("first.ta", "one");
        fixture.write_source("second.ta", "two");
        fixture.probe.show_as("assets/first.ta", "assets/aux/rock.ta");
        fixture.probe.show_as("assets/second.ta", "assets/aux/aux");
        CONJURE_REQUIRE_OK(fixture.database->scan());
        CHECK(logs.contains(
          core::log_level::WARN,
          "'assets://aux/rock.ta' has a name that is not portable: 'aux'; rename the folder to make it an asset"
        ));
        CHECK(logs.contains(
          core::log_level::WARN,
          "'assets://aux/aux' has a name that is not portable: 'aux'; rename the folder to make it an asset"
        ));
    }

    TEST_CASE("regression - the restart a refusal asks for gives shifted files their assets back") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        fixture.write_source("t1.ta", "one");
        fixture.write_source("t2.ta", "two");
        fixture.scan_and_import();
        const asset_id one = fixture.id_of("t1.ta");
        const asset_id two = fixture.id_of("t2.ta");
        move_outside_editor(*fixture.fileSystem, "assets/t2.ta", "assets/t3.ta");
        move_outside_editor(*fixture.fileSystem, "assets/t1.ta", "assets/t2.ta");
        CONJURE_CHECK_ERROR(fixture.database->add_file("assets://t3.ta"), assets_error::DUPLICATE_UUID);
        CONJURE_REQUIRE_OK(fixture.database->scan());
        CHECK(fixture.database->find_by_path("assets://t2.ta") == std::optional<asset_id>(one));
        CHECK(fixture.database->find_by_path("assets://t3.ta") == std::optional<asset_id>(two));
    }

    TEST_CASE("regression - code sweep F299 add_file asks a file again that a scan left out as a copy") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        fixture.write_source("robot.ta", "sub Body\nrobot");
        fixture.scan_and_import();
        const asset_id robot = fixture.id_of("robot.ta");
        const asset_id body = fixture.id_of("robot.ta#Body");
        copy_outside_editor(*fixture.fileSystem, "assets/robot.ta", "assets/kept/robot.ta");
        CONJURE_REQUIRE_OK(fixture.database->scan());
        const std::optional<asset_id> leftOut = fixture.database->find_by_path("assets://kept/robot.ta");
        REQUIRE(leftOut.has_value());
        REQUIRE(fixture.database->status_of(*leftOut) == std::optional(asset_record_status::DUPLICATE_UUID));
        const usize records = fixture.database->record_count();

        // While the original is there the answer is the scan's, and the record that says so stays.
        CONJURE_CHECK_ERROR(fixture.database->add_file("assets://kept/robot.ta"), assets_error::DUPLICATE_UUID);
        CHECK(fixture.database->find_by_path("assets://kept/robot.ta") == leftOut);
        CHECK(fixture.database->record_count() == records);

        SUBCASE("the original goes: the file is the asset, and the record of the copy ends") {
            CONJURE_REQUIRE_OK(fixture.fileSystem->remove("assets/robot.ta"));
            CONJURE_REQUIRE_OK(fixture.fileSystem->remove("assets/robot.ta.meta"));
            CONJURE_REQUIRE_OK(fixture.database->mark_source_missing(robot));
            const core::result<asset_id> added = fixture.database->add_file("assets://kept/robot.ta");
            CONJURE_REQUIRE_OK(added);
            CHECK(added.value() == robot);
            CHECK(fixture.database->find_by_path("assets://kept/robot.ta") == std::optional<asset_id>(robot));
            CHECK(fixture.database->find_by_path("assets://kept/robot.ta#Body") == std::optional<asset_id>(body));
            CHECK(fixture.database->status_of(robot) == std::optional(asset_record_status::OK));
            CHECK_FALSE(fixture.database->find(*leftOut).has_value());
            CHECK(fixture.database->record_count() == records - 1);
            CHECK(fixture.database->stale_ids().empty());
        }
        SUBCASE("its meta is deleted, as the refusal says: the file is an asset of its own") {
            CONJURE_REQUIRE_OK(fixture.fileSystem->remove("assets/kept/robot.ta.meta"));
            const core::result<asset_id> added = fixture.database->add_file("assets://kept/robot.ta");
            CONJURE_REQUIRE_OK(added);
            CHECK(added.value() != robot);
            CHECK(added.value() != *leftOut);
            CHECK(fixture.database->find_by_path("assets://kept/robot.ta") == std::optional<asset_id>(added.value()));
            CHECK(fixture.database->find_by_path("assets://robot.ta") == std::optional<asset_id>(robot));
            CHECK_FALSE(fixture.database->find(*leftOut).has_value());
            CHECK(fixture.database->record_count() == records);
        }

        // A file that is known and not left out is refused as before.
        CONJURE_CHECK_ERROR(fixture.database->add_file("assets://kept/robot.ta"), core::error_code::ALREADY_EXISTS);
    }

    TEST_CASE("asset_database - a held cycle check runs once, when the hold ends") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        fixture.write_source("a.ta", "a");
        fixture.write_source("b.ta", "b");
        fixture.scan_and_import();
        const asset_id a = fixture.id_of("a.ta");
        const asset_id b = fixture.id_of("b.ta");
        fixture.write_source("a.ta", "dep " + b.to_string() + "\na");
        fixture.write_source("b.ta", "dep " + a.to_string() + "\nb");
        fixture.scan_and_import();
        REQUIRE(fixture.database->status_of(a) == asset_record_status::CYCLIC_DEPENDENCY);
        REQUIRE(fixture.database->status_of(b) == asset_record_status::CYCLIC_DEPENDENCY);

        // Both members are moved in one go, as hot reload finds them after a folder was renamed.
        move_outside_editor(*fixture.fileSystem, "assets/a.ta", "assets/moved/a.ta");
        move_outside_editor(*fixture.fileSystem, "assets/b.ta", "assets/moved/b.ta");
        CONJURE_REQUIRE_OK(fixture.database->mark_source_missing(a));
        CONJURE_REQUIRE_OK(fixture.database->mark_source_missing(b));
        fixture.database->hold_cycle_check();
        fixture.database->hold_cycle_check();   // holds nest
        CONJURE_REQUIRE_OK(fixture.database->add_file("assets://moved/a.ta"));
        CONJURE_REQUIRE_OK(fixture.database->add_file("assets://moved/b.ta"));
        fixture.database->release_cycle_check();
        CHECK(fixture.database->status_of(a) == asset_record_status::OK);   // the check still waits
        fixture.database->release_cycle_check();
        CHECK(fixture.database->status_of(a) == asset_record_status::CYCLIC_DEPENDENCY);
        CHECK(fixture.database->status_of(b) == asset_record_status::CYCLIC_DEPENDENCY);
        CHECK(fixture.database->find_by_path("assets://moved/a.ta") == std::optional<asset_id>(a));
        CHECK(fixture.database->find_by_path("assets://moved/b.ta") == std::optional<asset_id>(b));
    }

    TEST_CASE("regression - add_file restores a different uuid beside a missing record") {
        pipeline_fixture fixture = {};
        auto &database = *fixture.database;
        auto &files = *fixture.fileSystem;
        fixture.write_source("prop.ta", "first");
        fixture.scan_and_import();
        const auto old = fixture.id_of("prop.ta");
        CONJURE_REQUIRE_OK(files.remove("assets/prop.ta.meta"));
        fixture.scan_and_import();
        const auto current = fixture.id_of("prop.ta");
        REQUIRE(current != old);
        const auto meta = files.read_file("assets/prop.ta.meta");
        CONJURE_REQUIRE_OK(meta);
        CONJURE_REQUIRE_OK(database.delete_asset(current));
        REQUIRE(fixture.id_of("prop.ta") == old);
        fixture.write_source("prop.ta", "restored");
        CONJURE_CHECK_ERROR(database.add_file("assets://prop.ta"), core::error_code::ALREADY_EXISTS);
        CHECK_FALSE(files.exists("assets/prop.ta.meta"));
        CONJURE_REQUIRE_OK(files.write_file("assets/prop.ta.meta", meta.value()));
        const auto restored = database.add_file("assets://prop.ta");
        CONJURE_REQUIRE_OK(restored);
        CHECK(restored.value() == current);
        CHECK(fixture.id_of("prop.ta") == current);
        CHECK(database.status_of(old) == asset_record_status::MISSING_SOURCE);
        fixture.scan_and_import();
        CHECK(fixture.id_of("prop.ta") == current);
        CONJURE_REQUIRE_OK(database.delete_asset(current));
        CHECK(fixture.id_of("prop.ta") == old);
    }

    TEST_CASE("asset_database - a record that shares its path is still found after the other record moved away") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        SUBCASE("the record that moves is the one the path named") {
            fixture.write_source("prop.ta", "prop");
            fixture.scan_and_import();
            const asset_id first = fixture.id_of("prop.ta");

            // The meta is lost (deleted by mistake, never committed). The file is a new asset then, and the
            // record of the asset it was waits at the same path as missing: its meta may come back.
            CONJURE_REQUIRE_OK(fixture.fileSystem->remove("assets/prop.ta.meta"));
            fixture.scan_and_import();
            const std::optional<asset_id> second = fixture.database->find_by_path("assets://prop.ta");
            REQUIRE(second.has_value());
            REQUIRE(*second != first);
            REQUIRE(fixture.database->status_of(first) == std::optional(asset_record_status::MISSING_SOURCE));
            const usize records = fixture.database->record_count();

            // The file is moved with its new meta outside the editor. Its record follows it, and the path it
            // left names the first asset again: that is how its file is recognised when it comes back there.
            move_outside_editor(*fixture.fileSystem, "assets/prop.ta", "assets/kept/prop.ta");
            CONJURE_REQUIRE_OK(fixture.database->mark_source_missing(*second));
            const core::result<asset_id> added = fixture.database->add_file("assets://kept/prop.ta");
            CONJURE_REQUIRE_OK(added);
            CHECK(added.value() == *second);
            CHECK(fixture.database->find_by_path("assets://kept/prop.ta") == second);
            CHECK(fixture.database->find_by_path("assets://prop.ta") == std::optional<asset_id>(first));
            CHECK(fixture.database->status_of(first) == std::optional(asset_record_status::MISSING_SOURCE));
            CHECK(fixture.database->record_count() == records);
        }
        SUBCASE("the record that moves is one the path did not name") {
            logs.allow_errors();   // the scan reports the meta it cannot read
            fixture.write_source("robot.ta", "sub Body\nrobot");
            fixture.scan_and_import();
            const asset_id robot = fixture.id_of("robot.ta");
            const asset_id body = fixture.id_of("robot.ta#Body");
            const std::string meta = fixture.fileSystem->read_text_file("assets/robot.ta.meta").value();

            // A merge leaves its markers in the meta. The scan cannot read it: the path has a record that says
            // so, and the asset's own records wait at the same path as missing.
            CONJURE_REQUIRE_OK(fixture.fileSystem->write_file("assets/robot.ta.meta", bytes_of("<<<<<<< ours\n")));
            CONJURE_REQUIRE_OK(fixture.database->scan());
            REQUIRE(fixture.database->status_of(robot) == std::optional(asset_record_status::MISSING_SOURCE));
            const usize records = fixture.database->record_count();

            // The user deletes the model and puts the last good version of it and its meta into another folder.
            // The asset follows it there, and the record of the unreadable meta is still found at its path.
            CONJURE_REQUIRE_OK(fixture.fileSystem->remove("assets/robot.ta"));
            fixture.write_source("fixed/robot.ta", "sub Body\nrobot");
            CONJURE_REQUIRE_OK(fixture.fileSystem->write_file("assets/fixed/robot.ta.meta", bytes_of(meta)));
            const core::result<asset_id> added = fixture.database->add_file("assets://fixed/robot.ta");
            CONJURE_REQUIRE_OK(added);
            CHECK(added.value() == robot);
            CHECK(fixture.database->find_by_path("assets://fixed/robot.ta") == std::optional<asset_id>(robot));
            CHECK(fixture.database->find_by_path("assets://fixed/robot.ta#Body") == std::optional<asset_id>(body));
            CHECK_FALSE(fixture.database->find_by_path("assets://robot.ta#Body").has_value());
            const std::optional<asset_id> unreadable = fixture.database->find_by_path("assets://robot.ta");
            REQUIRE(unreadable.has_value());
            CHECK(*unreadable != robot);
            CHECK(fixture.database->status_of(*unreadable) == std::optional(asset_record_status::META_INVALID));
            CHECK(fixture.database->record_count() == records);
        }
    }
}
