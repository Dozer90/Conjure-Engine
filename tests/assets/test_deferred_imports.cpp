#include "conjure/testing/doctest.h"
#include "conjure/testing/log_capture.h"
#include "assets_test_support.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/assets/file_watcher.h"
#include "conjure/assets/hot_reload.h"
#include "conjure/core/jobs/job_system.h"

#include <array>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The imports the editor's start puts off (code sweep F732): asset_database's deferred list, the order and size of its
// batches, what takes a source off it, when the import log and the snapshot are written, and hot reload beside it.

using namespace conjure;
using namespace conjure::assets;
using namespace conjure::assets::testing;

namespace {
    /// <summary>
    /// test_importer under another id and with its version: nothing in a cached file tells the two apart. Only a
    /// meta that names it chooses it for a .ta file.
    /// </summary>
    class second_importer final : public asset_importer {
        public:
            static constexpr std::string_view ID = "conjure.test.text.second";

        private:
            test_importer mInner = {};

        public:
            second_importer();
            ~second_importer() override;

        public:
            [[nodiscard]] std::string_view id() const noexcept override;
            [[nodiscard]] u32 version() const noexcept override;
            [[nodiscard]] std::span<const std::string_view> extensions() const noexcept override;
            [[nodiscard]] core::json::document default_settings() const override;
            [[nodiscard]] core::result<import_output> import(import_context &context) const override;
    };

    second_importer::second_importer() {}

    second_importer::~second_importer() {}

    std::string_view second_importer::id() const noexcept {
        return ID;
    }

    u32 second_importer::version() const noexcept {
        return mInner.version();
    }

    std::span<const std::string_view> second_importer::extensions() const noexcept {
        static constexpr std::array<std::string_view, 1> EXTENSIONS = {".second"};
        return EXTENSIONS;
    }

    core::json::document second_importer::default_settings() const {
        return mInner.default_settings();
    }

    core::result<import_output> second_importer::import(import_context &context) const {
        return mInner.import(context);
    }

    constexpr std::string_view IMPORT_LOG = ".conjure/cache/import_log.txt";

    /// <summary>
    /// Scans, which leaves every new source stale, and defers them all.
    /// </summary>
    void scan_and_defer(pipeline_fixture &fixture) {
        CONJURE_REQUIRE_OK(fixture.database->scan());
        fixture.database->defer_stale_imports();
    }

    [[nodiscard]] bool has_blob(const pipeline_fixture &fixture, const asset_id &id) {
        return fixture.cache().contains(id);
    }

    void check_progress(const asset_database &database, u32 total, u32 remaining) {
        const deferred_import_progress progress = database.deferred_imports();
        CHECK(progress.total == total);
        CHECK(progress.remaining == remaining);
    }

    /// <summary>
    /// The next start of the editor: 'restarted' reads the snapshot the fixture's database last wrote, and scans.
    /// </summary>
    void start_again(asset_database &restarted) {
        CONJURE_REQUIRE_OK(restarted.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(restarted.add_mount("engine", "engine"));
        CONJURE_REQUIRE_OK(restarted.open(".conjure/cache", "test"));
        CONJURE_REQUIRE_OK(restarted.scan());
    }
}

TEST_SUITE("assets/deferred_imports") {
    TEST_CASE("asset_database - deferred imports run a batch at a time, the smallest source first") {
        pipeline_fixture fixture = {};
        fixture.write_source("a.ta", "the longest of the four");
        fixture.write_source("b.ta", "short");
        fixture.write_source("c.ta", "a middle one");
        fixture.write_source("d.ta", "the longer one");
        check_progress(*fixture.database, 0, 0);
        scan_and_defer(fixture);
        const asset_id longest = fixture.id_of("a.ta");
        const asset_id shortest = fixture.id_of("b.ta");
        const asset_id middle = fixture.id_of("c.ta");
        const asset_id longer = fixture.id_of("d.ta");
        check_progress(*fixture.database, 4, 4);
        CHECK(fixture.database->is_import_deferred(longest));
        CHECK(fixture.database->is_stale(longest));

        const deferred_import_limits two = {.sources = 2};
        CHECK(fixture.database->next_deferred(two) == std::vector<asset_id>{shortest, middle});
        const core::result<import_report> first = fixture.database->import_deferred(two, fixture.jobs);
        CONJURE_REQUIRE_OK(first);
        CHECK(first.value().sourcesImported == 2);
        CHECK(has_blob(fixture, shortest));
        CHECK(has_blob(fixture, middle));
        CHECK_FALSE(has_blob(fixture, longer));
        CHECK_FALSE(has_blob(fixture, longest));
        CHECK_FALSE(fixture.database->is_import_deferred(shortest));
        check_progress(*fixture.database, 4, 2);

        CONJURE_REQUIRE_OK(fixture.database->import_deferred(two, fixture.jobs));
        check_progress(*fixture.database, 4, 0);
        CHECK(fixture.database->stale_ids().empty());
        const core::result<import_report> none = fixture.database->import_deferred(two, fixture.jobs);
        CONJURE_REQUIRE_OK(none);
        CHECK(none.value().sourcesImported == 0);
    }

    TEST_CASE("asset_database - a batch of deferred imports ends before its source files pass the size limit") {
        pipeline_fixture fixture = {};
        fixture.write_source("a.ta", std::string(10, 'a'));
        fixture.write_source("b.ta", std::string(20, 'b'));
        fixture.write_source("c.ta", std::string(30, 'c'));
        fixture.write_source("d.ta", std::string(100, 'd'));
        scan_and_defer(fixture);
        const asset_id huge = fixture.id_of("d.ta");
        const deferred_import_limits limits = {.sources = 8, .sourceBytes = 50};

        // 10 + 20 fit and 30 more do not. Then 30, since 100 more do not. The one that is over the limit by
        // itself goes alone.
        CONJURE_REQUIRE_OK(fixture.database->import_deferred(limits, fixture.jobs));
        check_progress(*fixture.database, 4, 2);
        CONJURE_REQUIRE_OK(fixture.database->import_deferred(limits, fixture.jobs));
        check_progress(*fixture.database, 4, 1);
        CHECK(fixture.database->next_deferred(limits) == std::vector<asset_id>{huge});
        CONJURE_REQUIRE_OK(fixture.database->import_deferred(limits, fixture.jobs));
        check_progress(*fixture.database, 4, 0);
        CHECK(has_blob(fixture, huge));
    }

    TEST_CASE("asset_database - a deferred source leaves the list however its turn ends") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        fixture.write_source("changed.ta", "changed");
        fixture.write_source("deleted.ta", "deleted");
        fixture.write_source("gone.ta", "gone");
        fixture.write_source("fails.ta", "fail\nfails");
        fixture.write_source("kept.ta", "kept");
        scan_and_defer(fixture);
        const asset_id changed = fixture.id_of("changed.ta");
        const asset_id fails = fixture.id_of("fails.ta");

        // An import that names it, as hot reload's does for a file that was saved.
        CONJURE_REQUIRE_OK(fixture.database->import(std::array{changed}, fixture.jobs));
        check_progress(*fixture.database, 5, 4);

        // Deleted in the editor it leaves at once. A file that went away keeps its place until its turn, which has
        // nothing to import.
        const asset_id deleted = fixture.id_of("deleted.ta");
        CONJURE_REQUIRE_OK(fixture.database->delete_asset(deleted));
        CHECK_FALSE(fixture.database->is_import_deferred(deleted));
        CONJURE_REQUIRE_OK(fixture.database->mark_source_missing(fixture.id_of("gone.ta")));
        check_progress(*fixture.database, 5, 3);
        const core::result<import_report> rest = fixture.database->import_deferred({.sources = 8}, fixture.jobs);
        CONJURE_REQUIRE_OK(rest);
        CHECK(rest.value().sourcesImported == 1);
        CHECK(rest.value().sourcesFailed == 1);
        CHECK(rest.value().sourcesSkipped == 1);
        CHECK(has_blob(fixture, fixture.id_of("kept.ta")));
        check_progress(*fixture.database, 5, 0);

        // The one that failed waits for a change to its file, as after any import.
        CHECK(fixture.database->status_of(fails) == std::optional(asset_record_status::IMPORT_FAILED));
        CHECK_FALSE(fixture.database->is_import_deferred(fails));
        CHECK(fixture.fileSystem->exists(IMPORT_LOG));
    }

    TEST_CASE("asset_database - import_deferred_for imports the deferred sources among the ids and nothing else") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        fixture.write_source("model.ta", "sub Body\nmodel");
        fixture.scan_and_import();
        const asset_id body = fixture.id_of("model.ta#Body");
        fixture.write_source("model.ta", "sub Body\nmodel, edited");
        fixture.write_source("other.ta", "other");
        fixture.write_source("fails.ta", "fail\nfails");
        scan_and_defer(fixture);
        const asset_id model = fixture.id_of("model.ta");
        const asset_id other = fixture.id_of("other.ta");
        const asset_id fails = fixture.id_of("fails.ta");
        check_progress(*fixture.database, 3, 3);
        CHECK(fixture.database->is_import_deferred(body));   // answers for its source

        // Stale, but it came after the list was made.
        fixture.write_source("late.ta", "late");
        const core::result<asset_id> late = fixture.database->add_file("assets://late.ta");
        CONJURE_REQUIRE_OK(late);

        const std::array<asset_id, 4> needed = {body, model, late.value(), test_id(999)};
        const core::result<import_report> now = fixture.database->import_deferred_for(needed, fixture.jobs);
        CONJURE_REQUIRE_OK(now);
        CHECK(now.value().sourcesImported == 1);
        CHECK(now.value().sourcesSkipped == 0);
        CHECK(text_of(fixture.cache().read(model).value().payload) == "model, edited");
        CHECK_FALSE(has_blob(fixture, other));
        CHECK(fixture.database->is_stale(late.value()));
        check_progress(*fixture.database, 3, 2);

        // One that failed is not tried again by the next load that names it.
        const std::array<asset_id, 1> broken = {fails};
        const core::result<import_report> tried = fixture.database->import_deferred_for(broken, fixture.jobs);
        CONJURE_REQUIRE_OK(tried);
        CHECK(tried.value().sourcesFailed == 1);
        const core::result<import_report> again = fixture.database->import_deferred_for(broken, fixture.jobs);
        CONJURE_REQUIRE_OK(again);
        CHECK(again.value().sourcesFailed == 0);
    }

    TEST_CASE("asset_database - advance_deferred puts what is wanted soon at the head of the list") {
        pipeline_fixture fixture = {};
        fixture.write_source("a.ta", "1");
        fixture.write_source("b.ta", "22");
        fixture.write_source("c.ta", "333");
        scan_and_defer(fixture);
        const asset_id first = fixture.id_of("a.ta");
        const asset_id second = fixture.id_of("b.ta");
        const asset_id third = fixture.id_of("c.ta");
        fixture.database->advance_deferred(std::array{third, test_id(999)});
        CHECK(fixture.database->next_deferred({.sources = 8}) == std::vector<asset_id>{third, first, second});
        check_progress(*fixture.database, 3, 3);
    }

    TEST_CASE("asset_database - a large source that is needed now is named in the log before the wait") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        fixture.write_source("castle.ta", std::string(usize{17} * 1024 * 1024, 'x'));
        fixture.write_source("stone.ta", "stone");
        scan_and_defer(fixture);
        const std::array<asset_id, 2> needed = {fixture.id_of("castle.ta"), fixture.id_of("stone.ta")};
        CONJURE_REQUIRE_OK(fixture.database->import_deferred_for(needed, fixture.jobs));
        CHECK(logs.contains(core::log_level::INFO, "importing 'assets://castle.ta' (17 MB) before its turn"));
        CHECK_FALSE(logs.contains("importing 'assets://stone.ta'"));
    }

    TEST_CASE("asset_database - the deferred imports write one import log, with every failure since they began") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        fixture.write_source("fails.ta", "fail\nx");
        fixture.write_source("warns.ta", "warn careful\nwarns");
        fixture.write_source("last.ta", "the last and the longest of them");
        scan_and_defer(fixture);
        const std::array<asset_id, 1> fails = {fixture.id_of("fails.ta")};
        CONJURE_REQUIRE_OK(fixture.database->import_deferred_for(fails, fixture.jobs));
        CONJURE_REQUIRE_OK(fixture.database->import_deferred({.sources = 1}, fixture.jobs));
        check_progress(*fixture.database, 3, 1);
        CHECK_FALSE(fixture.fileSystem->exists(IMPORT_LOG));
        CHECK(logs.contains(core::log_level::WARN, "careful"));   // told at once, whoever asked for the import

        CONJURE_REQUIRE_OK(fixture.database->import_deferred({.sources = 1}, fixture.jobs));
        const core::result<std::string> log = fixture.fileSystem->read_text_file(IMPORT_LOG);
        CONJURE_REQUIRE_OK(log);
        CHECK(log.value().find("imported 2 source(s)") != std::string::npos);
        CHECK(log.value().find("assets://fails.ta") != std::string::npos);
        CHECK(log.value().find("careful") != std::string::npos);

        // The snapshot has all of it: only the one that failed is imported by the next start.
        asset_database restarted(*fixture.fileSystem, fixture.importers, fixture.manager->types(), &fixture.jobs);
        start_again(restarted);
        CHECK(restarted.stale_ids() == std::vector<asset_id>{fails[0]});
    }

    TEST_CASE("asset_database - many deferred imports save the snapshot now and then, not each time") {
        using operation = probe_file_system::operation;
        pipeline_fixture fixture(PROBED_DATABASE);
        for (u32 index = 0; index < 60; ++index) {
            fixture.write_source(std::format("s{:02}.ta", index), "source");
        }
        scan_and_defer(fixture);
        fixture.probe.reset_counts();
        for (u32 count = 0; count < 60; ++count) {
            CONJURE_REQUIRE_OK(fixture.database->import_deferred({.sources = 1}, fixture.jobs));
        }
        check_progress(*fixture.database, 60, 0);
        CHECK(fixture.probe.count(operation::WRITE_FILE_ATOMIC, "db.bin") == 3);   // after 25, after 50, at the end
        CHECK(fixture.probe.count(operation::WRITE_FILE_ATOMIC, "import_log.txt") == 1);
    }

    TEST_CASE("asset_database - the next start imports what was still deferred when the editor was closed") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        fixture.write_source("a.ta", "first");
        fixture.write_source("b.ta", "and second");
        scan_and_defer(fixture);
        const asset_id second = fixture.id_of("b.ta");
        CONJURE_REQUIRE_OK(fixture.database->import_deferred({.sources = 1}, fixture.jobs));
        fixture.database->stop_deferring_imports();
        check_progress(*fixture.database, 2, 0);
        CHECK(logs.contains(core::log_level::INFO, "1 source(s) imported, 0 failed, 1 left for the next start"));
        CHECK(fixture.database->stale_ids() == std::vector<asset_id>{second});
        const core::result<import_report> nothing =
          fixture.database->import_deferred_for(std::array{second}, fixture.jobs);
        CONJURE_REQUIRE_OK(nothing);
        CHECK(nothing.value().sourcesImported == 0);

        asset_database restarted(*fixture.fileSystem, fixture.importers, fixture.manager->types(), &fixture.jobs);
        start_again(restarted);
        CHECK(restarted.stale_ids() == std::vector<asset_id>{second});
    }

    TEST_CASE("asset_database - a source that lost a sub-asset is told first, and the snapshot waits for it") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        // Another model takes the uuid of the robot's Body while the robot is away for one start.
        fixture.write_source("robot.ta", "sub Body\nthe robot, in many more words than the copy has");
        fixture.scan_and_import();
        const asset_id robot = fixture.id_of("robot.ta");
        const std::string source = fixture.fileSystem->read_text_file("assets/robot.ta").value();
        const std::string meta = fixture.fileSystem->read_text_file("assets/robot.ta.meta").value();
        asset_meta copied = read_asset_meta(*fixture.fileSystem, "assets/robot.ta.meta").value();
        copied.id = test_id(77);
        fixture.write_source("copy.ta", "sub Body\ncopy");
        CONJURE_REQUIRE_OK(write_asset_meta(*fixture.fileSystem, "assets/copy.ta.meta", copied));
        CONJURE_REQUIRE_OK(fixture.fileSystem->remove("assets/robot.ta"));
        CONJURE_REQUIRE_OK(fixture.fileSystem->remove("assets/robot.ta.meta"));
        fixture.scan_and_import();
        REQUIRE(fixture.database->status_of(test_id(77)) == std::optional(asset_record_status::OK));

        fixture.write_source("robot.ta", source);
        CONJURE_REQUIRE_OK(fixture.fileSystem->write_file("assets/robot.ta.meta", bytes_of(meta)));
        fixture.write_source("small.ta", "s");
        scan_and_defer(fixture);
        const asset_id small = fixture.id_of("small.ta");
        CHECK(fixture.database->next_deferred({.sources = 8}) == std::vector<asset_id>{robot, small});

        // Closed before its turn, with another source imported: the next start still finds that it is owed.
        CONJURE_REQUIRE_OK(fixture.database->import_deferred_for(std::array{small}, fixture.jobs));
        fixture.database->stop_deferring_imports();
        asset_database restarted(*fixture.fileSystem, fixture.importers, fixture.manager->types(), &fixture.jobs);
        start_again(restarted);
        CHECK(restarted.is_stale(robot));
    }

    TEST_CASE("asset_database - an importer switch is still known when the editor closes before the source's turn") {
        pipeline_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.importers.register_importer(std::make_unique<second_importer>()));
        fixture.write_source("a.ta", "text");
        fixture.scan_and_import();
        const asset_id source = fixture.id_of("a.ta");

        // Pulled while the editor was closed. Version, settings and source are what the cached file was made from.
        asset_meta meta = fixture.database->read_meta(source).value();
        meta.importerId = std::string(second_importer::ID);
        CONJURE_REQUIRE_OK(write_asset_meta(*fixture.fileSystem, "assets/a.ta.meta", meta));
        scan_and_defer(fixture);
        REQUIRE(fixture.database->is_import_deferred(source));
        fixture.database->stop_deferring_imports();

        asset_database second(*fixture.fileSystem, fixture.importers, fixture.manager->types(), &fixture.jobs);
        start_again(second);
        CHECK(second.stale_ids() == std::vector<asset_id>{source});
        CONJURE_REQUIRE_OK(second.import_stale(fixture.jobs));
        CHECK(second.find(source)->importerId == second_importer::ID);

        // Imported by it now, and the start after that knows.
        asset_database third(*fixture.fileSystem, fixture.importers, fixture.manager->types(), &fixture.jobs);
        start_again(third);
        CHECK(third.stale_ids().empty());
    }

    TEST_CASE("asset_database - a sub-asset that only the pulled .meta knows is found in its deferred source") {
        pipeline_fixture fixture = {};
        fixture.write_source("car.ta", "sub Wheel\ncar");
        fixture.write_source("scene.ta", "dep-path assets://car.ta#Wheel\nscene");
        fixture.scan_and_import();
        const asset_id car = fixture.id_of("car.ta");
        const asset_id wheel = fixture.id_of("car.ta#Wheel");
        const asset_id scene = fixture.id_of("scene.ta");
        // Another branch has the car without its wheel; back on this one the scene names the wheel as before.
        fixture.write_source("car.ta", "car, plain");
        fixture.scan_and_import();
        REQUIRE_FALSE(fixture.database->find(wheel).has_value());
        fixture.write_source("car.ta", "sub Wheel\ncar, whole again");
        fixture.write_source("other.ta", "other");
        scan_and_defer(fixture);
        REQUIRE_FALSE(fixture.database->find(wheel).has_value());
        CHECK(fixture.database->is_import_deferred(wheel));

        SUBCASE("by a load of it") {
            CONJURE_REQUIRE_OK(fixture.database->import_deferred_for(std::array{wheel}, fixture.jobs));
        }
        SUBCASE("by a scene that uses it") {
            const core::result<import_report> closure =
              fixture.database->import_deferred_closure(scene, fixture.jobs);
            CONJURE_REQUIRE_OK(closure);
            CHECK(closure.value().sourcesImported == 1);
        }
        CHECK(fixture.database->find(wheel).has_value());
        CHECK(has_blob(fixture, wheel));
        CHECK_FALSE(fixture.database->is_import_deferred(car));
        CHECK(fixture.database->is_import_deferred(fixture.id_of("other.ta")));
    }

    TEST_CASE("asset_database - import_deferred_closure follows what each new import turns out to use") {
        pipeline_fixture fixture = {};
        fixture.write_source("old.ta", "old");
        fixture.write_source("scene.ta", "dep-path old.ta\nscene");
        fixture.scan_and_import();
        fixture.write_source("old.ta", "old, edited");
        fixture.write_source("leaf.ta", "leaf");
        fixture.write_source("middle.ta", "dep-path leaf.ta\nmiddle");
        fixture.write_source("scene.ta", "dep-path middle.ta\nscene, edited");
        scan_and_defer(fixture);
        const asset_id scene = fixture.id_of("scene.ta");
        const core::result<import_report> closure = fixture.database->import_deferred_closure(scene, fixture.jobs);
        CONJURE_REQUIRE_OK(closure);
        CHECK(closure.value().sourcesImported == 3);
        CHECK(closure.value().changed.size() == 3);
        CHECK(has_blob(fixture, fixture.id_of("leaf.ta")));
        CHECK(fixture.database->is_import_deferred(fixture.id_of("old.ta")));   // the scene no longer uses it
    }

    TEST_CASE("asset_database - deferred_used_by names what is known to be needed, and more after each import") {
        pipeline_fixture fixture = {};
        fixture.write_source("leaf.ta", "leaf");
        fixture.write_source("middle.ta", "dep-path leaf.ta\nmiddle");
        fixture.write_source("scene.ta", "dep-path middle.ta\nscene");
        fixture.write_source("other.ta", "other");
        scan_and_defer(fixture);
        asset_database &database = *fixture.database;
        const asset_id scene = fixture.id_of("scene.ta");
        for (const std::string_view next : {"scene.ta", "middle.ta", "leaf.ta"}) {
            CAPTURE(next);
            const std::vector<asset_id> needed = database.deferred_used_by(scene);
            CHECK(needed == std::vector{fixture.id_of(next)});
            CONJURE_REQUIRE_OK(database.import_deferred_for(needed, fixture.jobs));
        }
        CHECK(database.deferred_used_by(scene).empty());
        CHECK(database.is_import_deferred(fixture.id_of("other.ta")));
    }

    TEST_CASE("asset_database - a reference that was turned round is no cycle while one end is still deferred") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        fixture.write_source("a.ta", "a");
        fixture.write_source("b.ta", "b");
        fixture.scan_and_import();
        fixture.write_source("a.ta", "dep-path b.ta\na uses b");
        fixture.scan_and_import();
        const asset_id a = fixture.id_of("a.ta");
        const asset_id b = fixture.id_of("b.ta");

        SUBCASE("a pull reverses it") {
            fixture.write_source("a.ta", "a alone");
            fixture.write_source("b.ta", "dep-path a.ta\nb uses a");
            scan_and_defer(fixture);
            CONJURE_REQUIRE_OK(fixture.database->import_deferred_for(std::array{b}, fixture.jobs));
            CHECK(fixture.database->status_of(b) == asset_record_status::OK);
            CHECK(fixture.database->status_of(a) == asset_record_status::OK);
            CONJURE_REQUIRE_OK(fixture.database->import_deferred_for(std::array{a}, fixture.jobs));
            CHECK(fixture.database->status_of(b) == asset_record_status::OK);
            CHECK(fixture.database->status_of(a) == asset_record_status::OK);
            CHECK_FALSE(logs.contains("dependency cycle"));
        }
        SUBCASE("a pull repairs a cycle in one of its files") {
            fixture.write_source("b.ta", "dep-path a.ta\nb uses a");
            fixture.scan_and_import();
            REQUIRE(fixture.database->status_of(a) == asset_record_status::CYCLIC_DEPENDENCY);
            fixture.write_source("b.ta", "b alone again");
            scan_and_defer(fixture);
            CHECK(fixture.database->status_of(a) == asset_record_status::OK);   // so a load reads it, and then b
            CONJURE_REQUIRE_OK(fixture.database->import_deferred_for(std::array{b}, fixture.jobs));
            CHECK(fixture.database->status_of(a) == asset_record_status::OK);
            CHECK(fixture.database->status_of(b) == asset_record_status::OK);
        }
        SUBCASE("a real cycle is told once both are imported") {
            fixture.write_source("a.ta", "dep-path b.ta\na still uses b");
            fixture.write_source("b.ta", "dep-path a.ta\nb uses a");
            scan_and_defer(fixture);
            CONJURE_REQUIRE_OK(fixture.database->import_deferred_for(std::array{b}, fixture.jobs));
            CHECK_FALSE(logs.contains("dependency cycle"));
            CONJURE_REQUIRE_OK(fixture.database->import_deferred_for(std::array{a}, fixture.jobs));
            CHECK(fixture.database->status_of(a) == asset_record_status::CYCLIC_DEPENDENCY);
            CHECK(fixture.database->status_of(b) == asset_record_status::CYCLIC_DEPENDENCY);
            CHECK(logs.contains(core::log_level::WARN, "dependency cycle"));
        }
    }

    TEST_CASE("asset_database - the deferred list ends when the last source on it is deleted") {
        pipeline_fixture fixture = {};
        fixture.write_source("a.ta", "a");
        fixture.write_source("b.ta", "b");
        scan_and_defer(fixture);
        const std::array<asset_id, 2> listed = {fixture.id_of("a.ta"), fixture.id_of("b.ta")};
        REQUIRE_FALSE(fixture.fileSystem->exists(IMPORT_LOG));
        CONJURE_REQUIRE_OK(fixture.database->delete_assets(listed));
        check_progress(*fixture.database, 2, 0);
        CHECK(fixture.fileSystem->exists(IMPORT_LOG));
    }

    TEST_CASE("asset_database - the deferred list ends when a deleted source's uuid became a sub-asset's") {
        // The uuid stayed on the list. Whoever waited for the whole list asked for it again and again, and got the
        // model it belongs to now, which is imported already.
        pipeline_fixture fixture = {};
        fixture.write_source("b.ta", "b");
        fixture.scan_and_import();
        fixture.write_source("a.ta", "a");
        fixture.write_source("other.ta", "other");
        scan_and_defer(fixture);
        const asset_id deleted = fixture.id_of("a.ta");
        const asset_id model = fixture.id_of("b.ta");
        const asset_id other = fixture.id_of("other.ta");
        CONJURE_REQUIRE_OK(fixture.database->delete_asset(deleted));

        // The references to the deleted asset are kept working by hand: a part of the model takes its uuid.
        asset_meta meta = fixture.database->read_meta(model).value();
        meta.subAssets.push_back(sub_asset_entry{.subPath = "Body", .id = deleted});
        CONJURE_REQUIRE_OK(write_asset_meta(*fixture.fileSystem, "assets/b.ta.meta", meta));
        fixture.write_source("b.ta", "sub Body\nb");
        CONJURE_REQUIRE_OK(fixture.database->import(std::array{model}, fixture.jobs));
        REQUIRE(fixture.id_of("b.ta#Body") == deleted);
        check_progress(*fixture.database, 2, 1);
        CHECK_FALSE(fixture.database->is_import_deferred(deleted));
        CHECK(fixture.database->next_deferred({.sources = 8}) == std::vector<asset_id>{other});
        CONJURE_REQUIRE_OK(
          fixture.database->import_deferred_for(fixture.database->next_deferred({.sources = 8}), fixture.jobs)
        );
        check_progress(*fixture.database, 2, 0);
    }

    TEST_CASE("asset_database - a source whose turn is over holds no save of the deferred imports back") {
        using operation = probe_file_system::operation;
        pipeline_fixture fixture(PROBED_DATABASE);
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        fixture.write_source("broken.ta", "fine at first");
        fixture.scan_and_import();
        fixture.write_source("broken.ta", "fail\nbroken");
        fixture.write_source("last.ta", "last");
        scan_and_defer(fixture);
        const asset_id broken = fixture.id_of("broken.ta");
        const core::result<import_report> tried =
          fixture.database->import_deferred_for(std::array{broken}, fixture.jobs);
        CONJURE_REQUIRE_OK(tried);
        REQUIRE(tried.value().sourcesFailed == 1);
        CONJURE_REQUIRE_OK(fixture.database->scan());   // an export's, which marks the failed one again

        fixture.probe.reset_counts();
        CONJURE_REQUIRE_OK(fixture.database->import_deferred({}, fixture.jobs));
        check_progress(*fixture.database, 2, 0);
        CHECK(fixture.probe.count(operation::WRITE_FILE_ATOMIC, "db.bin") == 1);
    }

    TEST_CASE("asset_database - a deferred source that is moved keeps its place and is imported where it is now") {
        pipeline_fixture fixture = {};
        fixture.write_source("a.ta", "moved");
        fixture.write_source("b.ta", "left alone");
        scan_and_defer(fixture);
        const asset_id moved = fixture.id_of("a.ta");
        CONJURE_REQUIRE_OK(fixture.database->move_asset(moved, "assets://folder/renamed.ta"));
        CHECK(fixture.database->is_import_deferred(moved));
        CHECK(fixture.database->next_deferred({}) == std::vector<asset_id>{moved});
        CONJURE_REQUIRE_OK(fixture.database->import_deferred({}, fixture.jobs));
        CHECK(fixture.id_of("folder/renamed.ta") == moved);
        CHECK(text_of(fixture.cache().read(moved).value().payload) == "moved");
        check_progress(*fixture.database, 2, 1);
    }

    TEST_CASE("asset_database - a scan in the middle of the deferred imports keeps the list") {
        pipeline_fixture fixture = {};   // as an export's scan does
        fixture.write_source("a.ta", "first");
        fixture.write_source("b.ta", "and second");
        scan_and_defer(fixture);
        CONJURE_REQUIRE_OK(fixture.database->import_deferred({.sources = 1}, fixture.jobs));
        CONJURE_REQUIRE_OK(fixture.database->scan());
        check_progress(*fixture.database, 2, 1);
        CONJURE_REQUIRE_OK(fixture.database->import_deferred({.sources = 1}, fixture.jobs));
        check_progress(*fixture.database, 2, 0);
        CHECK(fixture.database->stale_ids().empty());
    }

    TEST_CASE("hot_reload - arriving copies keep their turns unless edited or returning from missing") {
        pipeline_fixture fixture = {};
        polling_file_watcher watcher(*fixture.fileSystem, fixture.jobs, 0.0);
        hot_reload_controller controller(*fixture.database, *fixture.manager, watcher, fixture.jobs);
        watcher.add_root("assets");
        CONJURE_REQUIRE_OK(watcher.snapshot());
        std::vector<asset_id> copies = {};
        for (const auto *file : {"a.ta", "b.ta", "c.ta"}) {
            fixture.write_source(file, "one");
            const auto added = fixture.database->add_file(std::format("assets://{}", file));
            CONJURE_REQUIRE_OK(added);
            copies.push_back(added.value());
        }
        fixture.database->defer_copies(copies, {});
        u32 changed = 0;
        bool sourceAlone = false;
        SUBCASE("only the copies") {}
        SUBCASE("a source was edited before the poll") {
            fixture.write_source("b.ta", "now longer");
            changed = 1;
        }
        SUBCASE("a missing source is back with exactly its recorded stamp") {
            CONJURE_REQUIRE_OK(fixture.database->mark_source_missing(copies[1]));
            changed = 1;
        }
        SUBCASE("the source comes back alone while its meta stays in place") {
            // A newly arrived meta would independently request an import for a missing source.
            CONJURE_REQUIRE_OK(fixture.fileSystem->rename("assets/b.ta", "away.ta"));
            CONJURE_REQUIRE_OK(fixture.database->mark_source_missing(copies[1]));
            CONJURE_REQUIRE_OK(watcher.snapshot());
            CONJURE_REQUIRE_OK(fixture.fileSystem->rename("away.ta", "assets/b.ta"));
            REQUIRE(fixture.database->is_import_deferred(copies[1]));
            sourceAlone = true;
            changed = 1;
        }
        CONJURE_REQUIRE_OK(watcher.scan_now());
        CONJURE_REQUIRE_OK(watcher.scan_now());
        controller.update();
        if (sourceAlone) {
            CHECK(controller.last_report().changesSeen == 1);
        }
        CHECK(controller.last_report().sourcesReimported == changed);
        check_progress(*fixture.database, 3, 3 - changed);
        CHECK(has_blob(fixture, copies[1]) == (changed == 1));
    }

    TEST_CASE("hot_reload - the metas a scan wrote do not import sources whose import is deferred") {
        pipeline_fixture fixture = {};
        polling_file_watcher watcher(*fixture.fileSystem, fixture.jobs, 0.0);
        hot_reload_controller controller(*fixture.database, *fixture.manager, watcher, fixture.jobs);
        const auto look = [&]() {
            CONJURE_REQUIRE_OK(watcher.scan_now());
            CONJURE_REQUIRE_OK(watcher.scan_now());
            controller.update();
        };
        // The editor's start: the watcher looks first, and the scan writes a meta for each new file after that.
        fixture.write_source("a.ta", "first");
        fixture.write_source("b.ta", "and second");
        fixture.write_source("c.ta", "and the third");
        watcher.add_root("assets");
        CONJURE_REQUIRE_OK(watcher.snapshot());
        scan_and_defer(fixture);
        look();
        CHECK(controller.last_report().sourcesReimported == 0);
        check_progress(*fixture.database, 3, 3);

        // A source that is saved, and one whose settings are changed on disk, do not wait for their turn.
        const asset_id saved = fixture.id_of("a.ta");
        const asset_id switched = fixture.id_of("b.ta");
        fixture.write_source("a.ta", "first, edited meanwhile");
        asset_meta meta = fixture.database->read_meta(switched).value();
        meta.settings = core::json::object({{"upper", true}});
        CONJURE_REQUIRE_OK(write_asset_meta(*fixture.fileSystem, "assets/b.ta.meta", meta));
        look();
        CHECK(controller.last_report().sourcesReimported == 2);
        CHECK(text_of(fixture.cache().read(saved).value().payload) == "first, edited meanwhile");
        CHECK(has_blob(fixture, switched));
        CHECK_FALSE(has_blob(fixture, fixture.id_of("c.ta")));
        check_progress(*fixture.database, 3, 1);

        // Nor does one whose settings are changed through the database, which is the last one here.
        const asset_id edited = fixture.id_of("c.ta");
        asset_meta settings = fixture.database->read_meta(edited).value();
        settings.settings = core::json::object({{"upper", true}});
        CONJURE_REQUIRE_OK(fixture.database->write_meta(edited, settings));
        check_progress(*fixture.database, 3, 0);
        CHECK(fixture.fileSystem->exists(IMPORT_LOG));   // the list is over
        look();
        CHECK(controller.last_report().sourcesReimported == 1);
        CHECK(text_of(fixture.cache().read(edited).value().payload) == "AND THE THIRD");
    }
}
