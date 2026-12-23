#include "conjure/testing/doctest.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"
#include "assets_test_support.h"

#include "conjure/assets/asset_cooker.h"
#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_pack.h"
#include "conjure/assets/file_watcher.h"
#include "conjure/assets/hot_reload.h"
#include "conjure/core/vfs/native_file_system.h"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The asset pipeline on a real directory (code sweep F327). The other asset tests run on memory_file_system, which
// takes any rename and has no case rules of its own; only a failed delete has its real-disk case with the other
// deletes (test_asset_database.cpp). Each edit here changes the file's length, so a case never depends on how fine
// the disk's time stamps are.

using namespace conjure;
using namespace conjure::assets;
using namespace conjure::assets::testing;

namespace {
    /// <summary>
    /// The editor-side pipeline, a watcher and hot reload over a temp_directory: sources under "assets/", the
    /// cache under ".conjure/cache". 'projectFolder' picks the folder inside the temp_directory; the plain form
    /// uses the directory itself.
    /// </summary>
    struct disk_fixture {
        conjure::testing::temp_directory directory;
        core::vfs::native_file_system files;
        pipeline_fixture pipeline;
        polling_file_watcher watcher;
        hot_reload_controller controller;

        disk_fixture() :
            disk_fixture([](const conjure::testing::temp_directory &scratch) { return scratch.path(); }) {}

        explicit disk_fixture(std::filesystem::path (*projectFolder)(const conjure::testing::temp_directory &)) :
            directory("assets_native_fs"),
            files(projectFolder(directory)),
            pipeline(files),
            watcher(files, pipeline.jobs, 0.0),
            controller(*pipeline.database, *pipeline.manager, watcher, pipeline.jobs) {
            watcher.add_root("assets");
        }

        void write(std::string_view relativePath, std::string_view text) {
            CONJURE_REQUIRE_OK(files.write_file(std::string("assets/") + std::string(relativePath), bytes_of(text)));
        }

        /// <summary>
        /// Two watcher passes (debounce) plus a controller update; returns the controller's reloads.
        /// </summary>
        u32 tick() {
            CONJURE_REQUIRE_OK(watcher.scan_now());
            CONJURE_REQUIRE_OK(watcher.scan_now());
            controller.update();
            pipeline.manager->flush();
            return controller.reloads_this_frame();
        }

        u32 temporaries_left() {
            u32 count = 0;
            CONJURE_REQUIRE_OK(files.enumerate(
              "",
              core::vfs::enumerate_flags::RECURSIVE | core::vfs::enumerate_flags::FILES,
              [&count](std::string_view path, const core::vfs::file_stat &) {
                  count += path.find(".tmp") != std::string_view::npos ? 1u : 0u;
              }
            ));
            return count;
        }
    };
}

TEST_SUITE("assets/native_fs") {

    TEST_CASE("native_fs - scan, import, load, hot reload and export on a real directory") {
        using conjure::testing::temp_directory;
        std::filesystem::path (*projectFolder)(const temp_directory &) = nullptr;
        SUBCASE("in a plain folder") {
            projectFolder = [](const temp_directory &scratch) { return scratch.path(); };
        }
        SUBCASE("in a folder named outside ASCII") {
            projectFolder = [](const temp_directory &scratch) { return scratch.unicode(); };
        }
        SUBCASE("in a folder past MAX_PATH") {
            projectFolder = [](const temp_directory &scratch) { return scratch.deep(); };
        }
        disk_fixture fixture(projectFolder);
        conjure::testing::log_capture logs = {};
        fixture.write("robot.ta", "sub Body\nrobot v1");
        fixture.write("levels/scene.ta", "dep-path assets://robot.ta\nscene");
        fixture.pipeline.scan_and_import();
        const asset_id robot = fixture.pipeline.id_of("robot.ta");
        const asset_id body = fixture.pipeline.id_of("robot.ta#Body");
        const asset_id scene = fixture.pipeline.id_of("levels/scene.ta");
        CHECK(fixture.pipeline.database->stale_ids().empty());
        CHECK(fixture.files.exists("assets/robot.ta.meta"));
        CHECK(fixture.files.exists("assets/levels/scene.ta.meta"));
        CHECK(fixture.pipeline.cache().contains(body));

        const asset_handle handle = fixture.pipeline.manager->load(robot);
        fixture.pipeline.manager->flush();
        REQUIRE(handle.state() == asset_state::LOADED);
        CHECK(CONJURE_REQUIRE_NOT_NULL(handle.get<test_asset>()).content == "robot v1");

        // A second scan of the same files finds nothing to do: sizes, times and hashes read back as written.
        CONJURE_REQUIRE_OK(fixture.pipeline.database->scan());
        CHECK(fixture.pipeline.database->stale_ids().empty());

        // Saved again in another program. The import renames a new cached file over each old one, and the meta
        // and the database's snapshot over theirs: the step a real disk can refuse and the memory one cannot.
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        fixture.write("robot.ta", "sub Body\nrobot v2, saved again");
        CHECK(fixture.tick() == 1);
        CHECK(fixture.controller.last_report().sourcesReimported == 1);
        REQUIRE(handle.state() == asset_state::LOADED);
        CHECK(CONJURE_REQUIRE_NOT_NULL(handle.get<test_asset>()).content == "robot v2, saved again");
        CHECK(text_of(fixture.pipeline.cache().read(body).value().payload) == "Body:robot v2, saved again");
        CHECK(fixture.temporaries_left() == 0);

        // What that import wrote itself asks for nothing at the next look.
        CHECK(fixture.tick() == 0);
        CHECK(fixture.controller.last_report().sourcesReimported == 0);

        // The export writes its pack into the same directory.
        asset_cooker cooker(*fixture.pipeline.database, fixture.pipeline.cache(), fixture.files, fixture.pipeline.jobs);
        cook_settings settings = {};
        settings.outputDirectory = "export";
        settings.platform = "test";
        settings.roots = {scene};
        core::result<cook_report> cooked = cooker.cook(settings);
        CONJURE_REQUIRE_OK(cooked);
        CHECK(cooked.value().assetCount == 2);
        pack_reader pack = {};
        CONJURE_REQUIRE_OK(pack.open(fixture.files, "export/content.cpak"));
        CHECK(pack.find(scene) != nullptr);
        CHECK(pack.find(robot) != nullptr);
        CHECK(fixture.temporaries_left() == 0);

        // The next start reads the records back and finds every file as they say: a size or a write time that did
        // not survive the disk and db.bin would hash the sources again.
        asset_database reopened(
          fixture.files, fixture.pipeline.importers, fixture.pipeline.manager->types(), &fixture.pipeline.jobs
        );
        CONJURE_REQUIRE_OK(reopened.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(reopened.add_mount("engine", "engine"));
        CONJURE_REQUIRE_OK(reopened.open(".conjure/cache", "test"));
        const core::result<scan_report> scanned = reopened.scan();
        CONJURE_REQUIRE_OK(scanned);
        CHECK(scanned.value().filesScanned == 2);
        CHECK(scanned.value().hashed == 0);
        CHECK(scanned.value().stale.empty());
        CHECK(reopened.find_by_path("assets://robot.ta") == std::optional<asset_id>(robot));
        CHECK(reopened.find_by_path("assets://robot.ta#Body") == std::optional<asset_id>(body));

        // A meta, an import log or a db.bin that could not be written is only a warning.
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("native_fs - a rename on disk that only changes letter case is followed") {
        // On a disk that ignores case (Windows, the usual macOS volume) the old name still answers after the rename
        // (code sweep F299), which the cases on the memory file system stand two files in for. On a disk that tells
        // the two names apart it is a rename like any other, with the same result.
        conjure::testing::log_capture logs = {};
        disk_fixture fixture = {};
        asset_database &database = *fixture.pipeline.database;

        SUBCASE("of a source and its meta") {
            fixture.write("Robot.ta", "sub Body\nrobot");
            fixture.pipeline.scan_and_import();
            const asset_id robot = fixture.pipeline.id_of("Robot.ta");
            const asset_id body = fixture.pipeline.id_of("Robot.ta#Body");
            CONJURE_REQUIRE_OK(fixture.watcher.snapshot());

            move_outside_editor(fixture.files, "assets/Robot.ta", "assets/robot.ta");
            fixture.tick();
            CHECK(fixture.controller.last_report().sourcesReimported == 0);
            CHECK(database.find_by_path("assets://robot.ta") == std::optional<asset_id>(robot));
            CHECK(database.find_by_path("assets://robot.ta#Body") == std::optional<asset_id>(body));
            CHECK_FALSE(database.find_by_path("assets://Robot.ta").has_value());
            CHECK(database.status_of(robot) == std::optional(asset_record_status::OK));
            CHECK(database.record_count() == 2);

            // The same asset loads from where it is now, from the cached file of its one import.
            const asset_handle handle = fixture.pipeline.manager->load(robot);
            fixture.pipeline.manager->flush();
            REQUIRE(handle.state() == asset_state::LOADED);
            CHECK(CONJURE_REQUIRE_NOT_NULL(handle.get<test_asset>()).content == "robot");
        }
        SUBCASE("of the folder of a model and its side file") {
            fixture.write("Props/robot.bin", "mesh");
            fixture.write("Props/robot.ta", "side robot.bin\nrobot");
            fixture.pipeline.scan_and_import();
            const asset_id robot = fixture.pipeline.id_of("Props/robot.ta");
            CONJURE_REQUIRE_OK(fixture.watcher.snapshot());

            CONJURE_REQUIRE_OK(fixture.files.rename("assets/Props", "assets/props"));
            fixture.tick();
            CHECK(database.find_by_path("assets://props/robot.ta") == std::optional<asset_id>(robot));
            CHECK_FALSE(database.find_by_path("assets://Props/robot.ta").has_value());
            CHECK(database.status_of(robot) == std::optional(asset_record_status::OK));
            CHECK(database.owners_of_side_file("assets://props/robot.bin") == std::vector<asset_id>{robot});
            CHECK(database.owners_of_side_file("assets://Props/robot.bin").empty());

            // So an edit of the side file under its new name still reaches the model.
            fixture.write("props/robot.bin", "mesh, edited");
            fixture.tick();
            CHECK(fixture.controller.last_report().sourcesReimported == 1);
            CHECK(text_of(fixture.pipeline.cache().read(robot).value().payload) == "robot|mesh, edited");
        }
        CHECK(logs.count(core::log_level::WARN) == 0);
    }
}
