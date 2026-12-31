#include "conjure/testing/doctest.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/spin.h"
#include "assets_test_support.h"

#include "conjure/assets/asset_meta.h"
#include "conjure/assets/file_watcher.h"
#include "conjure/assets/hot_reload.h"
#include "conjure/core/vfs/memory_file_system.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

using namespace conjure;
using namespace conjure::assets;
using namespace conjure::assets::testing;

namespace {
    constexpr std::array<std::string_view, 1> ALTERNATE_EXTENSIONS = {".alt"};

    /// <summary>
    /// test_importer under another id, with its version and default settings: a switch between the
    /// two leaves every blob header input unchanged. The meta names it by id, so its extension
    /// does not matter.
    /// </summary>
    class alternate_text_importer final : public asset_importer {
        public:
            static constexpr std::string_view ID = "conjure.test.text.alternate";

        private:
            test_importer mInner = {};

        public:
            alternate_text_importer();
            ~alternate_text_importer() override;

        public:
            [[nodiscard]] std::string_view id() const noexcept override;
            [[nodiscard]] u32 version() const noexcept override;
            [[nodiscard]] std::span<const std::string_view> extensions() const noexcept override;
            [[nodiscard]] core::json::document default_settings() const override;
            [[nodiscard]] core::result<import_output> import(import_context &context) const override;
    };

    alternate_text_importer::alternate_text_importer() {}

    alternate_text_importer::~alternate_text_importer() {}

    std::string_view alternate_text_importer::id() const noexcept {
        return ID;
    }

    u32 alternate_text_importer::version() const noexcept {
        return mInner.version();
    }

    std::span<const std::string_view> alternate_text_importer::extensions() const noexcept {
        return ALTERNATE_EXTENSIONS;
    }

    core::json::document alternate_text_importer::default_settings() const {
        return mInner.default_settings();
    }

    core::result<import_output> alternate_text_importer::import(import_context &context) const {
        return mInner.import(context);
    }

    /// <summary>
    /// texture -> material (flagged RELOAD_WITH_DEPENDENCIES) -> consumer (unflagged) over the
    /// pipeline fixture, with a watcher and controller wired up and everything loaded.
    /// </summary>
    struct reload_fixture {
        pipeline_fixture pipeline;
        polling_file_watcher watcher;
        hot_reload_controller controller;
        asset_id texture = {};
        asset_id material = {};
        asset_id consumer = {};
        asset_handle textureHandle = {};
        asset_handle materialHandle = {};
        asset_handle consumerHandle = {};
        std::vector<asset_event> events = {};

        reload_fixture() :
            pipeline(0, asset_type_flags::NONE),
            watcher(*pipeline.fileSystem, pipeline.jobs, 0.0),
            controller(*pipeline.database, *pipeline.manager, watcher, pipeline.jobs) {
            pipeline.write_source("texture.ta", "pixels v1");
            pipeline.write_source("material.ta", "dep-path texture.ta\nshiny");
            pipeline.write_source("consumer.ta", "dep-path material.ta\nconsumer");
            pipeline.scan_and_import();
            texture = pipeline.id_of("texture.ta");
            material = pipeline.id_of("material.ta");
            consumer = pipeline.id_of("consumer.ta");
            watcher.add_root("assets");
            CONJURE_REQUIRE_OK(watcher.snapshot());
            static_cast<void>(pipeline.manager->subscribe([this](const asset_event &event) {
                events.push_back(event);
                events.back().error = nullptr;
            }));
            textureHandle = pipeline.manager->load(texture);
            materialHandle = pipeline.manager->load(material);
            consumerHandle = pipeline.manager->load(consumer);
            pipeline.manager->flush();
            REQUIRE(textureHandle.state() == asset_state::LOADED);
            REQUIRE(materialHandle.state() == asset_state::LOADED);
            REQUIRE(consumerHandle.state() == asset_state::LOADED);
            events.clear();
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

        usize count(asset_event_kind kind, const asset_id &id) const {
            usize total = 0;
            for (const asset_event &event : events) {
                if (event.kind == kind && event.id == id) {
                    ++total;
                }
            }
            return total;
        }
    };

    /// <summary>
    /// A pipeline with one worker, a watcher and a controller, for a load whose job has run while its result
    /// has not reached the manager. hold_worker() parks the worker in a job, so what the manager dispatches
    /// stays LOADING with its job queued. release_worker() lets the queued jobs run and waits for them: their
    /// results wait for the manager's next update(). frame() is an editor frame without that update.
    /// </summary>
    struct in_flight_fixture {
        std::shared_ptr<std::atomic<bool>> open = std::make_shared<std::atomic<bool>>(true);
        pipeline_fixture pipeline;
        polling_file_watcher watcher;
        hot_reload_controller controller;

        in_flight_fixture() : in_flight_fixture(asset_type_flags::NONE) {}

        explicit in_flight_fixture(asset_type_flags flags) :
            pipeline(1, flags),
            watcher(*pipeline.fileSystem, pipeline.jobs, 0.0),
            controller(*pipeline.database, *pipeline.manager, watcher, pipeline.jobs) {
            watcher.add_root("assets");
        }
        ~in_flight_fixture() {
            release_worker();   // also when a failed REQUIRE leaves the case early
        }

        in_flight_fixture(const in_flight_fixture &) = delete;
        in_flight_fixture &operator=(const in_flight_fixture &) = delete;

        [[nodiscard]] bool hold_worker() {
            open->store(false, std::memory_order_release);
            const auto entered = std::make_shared<std::atomic<bool>>(false);
            static_cast<void>(pipeline.jobs.schedule([gate = open, entered] {
                entered->store(true, std::memory_order_release);
                while (!gate->load(std::memory_order_acquire)) {
                    std::this_thread::yield();
                }
            }));
            return conjure::testing::spin_until_polls([&entered] {
                return entered->load(std::memory_order_acquire);
            });
        }

        void release_worker() {
            open->store(true, std::memory_order_release);
            pipeline.jobs.wait_idle();
        }

        void frame() {
            CONJURE_REQUIRE_OK(watcher.scan_now());
            CONJURE_REQUIRE_OK(watcher.scan_now());
            controller.update();
        }
    };
}

TEST_SUITE("assets/hot_reload") {

    TEST_CASE("regression - #113 the watcher logs each import warning with its source even for unchanged output") {
        reload_fixture fixture = {};
        fixture.pipeline.write_source("texture.ta", "warn first\nwarn second\npixels v1");
        const conjure::testing::log_capture logs = {};
        SUBCASE("normal update") {
            CHECK(fixture.tick() == 0);
        }
        SUBCASE("watch one kind of source") {
            CONJURE_REQUIRE_OK(fixture.watcher.scan_now());
            CONJURE_REQUIRE_OK(fixture.watcher.scan_now());
            fixture.controller.update_sources(".ta");
        }
        CHECK(fixture.controller.last_report().sourcesReimported == 1);
        const std::vector<std::string> lines = {"assets://texture.ta: first", "assets://texture.ta: second"};
        CHECK(logs.messages(core::log_level::WARN) == lines);
        CHECK(fixture.textureHandle.version() == 1);
    }

    TEST_CASE("regression - #113 a late side file notice does not repeat a direct or background warning") {
        reload_fixture fixture = {};
        auto &pipeline = fixture.pipeline;
        auto &database = *pipeline.database;
        pipeline.write_source("paint.bin", "red");
        pipeline.write_source("cart.ta", "side paint.bin\nwarn check paint\ncart");
        pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const std::array ids = {pipeline.id_of("cart.ta")};
        const std::vector<std::string> lines = {"assets://cart.ta: check paint"};
        pipeline.write_source("paint.bin", "blue");
        conjure::testing::log_capture logs = {};
        SUBCASE("direct import leaves the grouped message to the editor") {
            const auto report = database.import(ids, pipeline.jobs);
            CONJURE_REQUIRE_OK(report);
            CHECK(report->warnings == lines);
            CHECK(logs.count(core::log_level::WARN) == 0);
        }
        SUBCASE("the background list already logged it") {
            CONJURE_REQUIRE_OK(database.scan());
            database.defer_stale_imports();
            const auto report = database.import_deferred_for(ids, pipeline.jobs);
            CONJURE_REQUIRE_OK(report);
            CHECK(report->warnings == lines);
            CHECK(logs.messages(core::log_level::WARN) == lines);
        }
        logs.clear();
        fixture.tick();
        CHECK(fixture.controller.last_report().sourcesReimported == 1);
        CHECK(logs.count(core::log_level::WARN) == 0);
        CHECK(database.last_import(ids.front()).warnings == std::vector<std::string>{"check paint"});

        // A fresh edit of that side file can give exactly the same advice.
        pipeline.write_source("paint.bin", "green");
        fixture.tick();
        CHECK(fixture.controller.last_report().sourcesReimported == 1);
        CHECK(logs.messages(core::log_level::WARN) == lines);
    }

    TEST_CASE("regression - #113 an unchanged save stays quiet but new import settings can warn again") {
        reload_fixture fixture = {};
        constexpr std::string_view SOURCE = "warn check paint\n123";
        fixture.pipeline.write_source("texture.ta", SOURCE);
        conjure::testing::log_capture logs = {};
        fixture.tick();
        const std::vector<std::string> lines = {"assets://texture.ta: check paint"};
        CHECK(logs.messages(core::log_level::WARN) == lines);
        logs.clear();
        fixture.tick();
        CHECK(fixture.controller.last_report().sourcesReimported == 0);
        fixture.pipeline.write_source("texture.ta", SOURCE);
        fixture.tick();
        CHECK(fixture.controller.last_report().sourcesReimported == 1);
        CHECK(logs.count(core::log_level::WARN) == 0);

        auto meta = fixture.pipeline.database->read_meta(fixture.texture);
        CONJURE_REQUIRE_OK(meta);
        meta->settings = core::json::object({{"upper", true}});
        CONJURE_REQUIRE_OK(write_asset_meta(*fixture.pipeline.fileSystem, "assets/texture.ta.meta", *meta));
        fixture.tick();
        CHECK(fixture.controller.last_report().sourcesReimported == 1);
        CHECK(logs.messages(core::log_level::WARN) == lines);
    }

    TEST_CASE("hot_reload - watching sources of one kind leaves other files and loaded assets alone") {
        reload_fixture fixture = {};
        const auto changed = fixture.pipeline.database->find(fixture.texture);
        REQUIRE(changed.has_value());
        fixture.pipeline.write_source("texture.ta", "different pixels");
        fixture.pipeline.write_source("untouched.bytes", "not watched");
        fixture.pipeline.write_source("new.ta", "also watched");
        CONJURE_REQUIRE_OK(fixture.watcher.scan_now());
        CONJURE_REQUIRE_OK(fixture.watcher.scan_now());
        fixture.controller.update_sources(".ta");
        fixture.pipeline.manager->flush();

        CHECK(fixture.controller.last_report().changesSeen == 2);
        CHECK(fixture.controller.last_report().sourcesReimported == 2);
        CHECK_FALSE(fixture.pipeline.database->find_by_path("assets://untouched.bytes").has_value());
        CHECK(fixture.pipeline.database->find_by_path("assets://new.ta").has_value());
        const auto imported = fixture.pipeline.database->find(fixture.texture);
        REQUIRE(imported.has_value());
        CHECK(imported->sourceHash != changed->sourceHash);
        CHECK(fixture.textureHandle.version() == 1);
        CHECK(fixture.events.empty());
    }

    TEST_CASE("hot_reload - a source filter leaves a different importer that reads the file alone") {
        reload_fixture fixture = {};
        auto &pipeline = fixture.pipeline;
        CONJURE_REQUIRE_OK(pipeline.fileSystem->write_file("assets/shared.cs", bytes_of("A")));
        pipeline.write_source("texture.ta", "side shared.cs\npixels");
        pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        REQUIRE(text_of(pipeline.cache().read(fixture.texture).value().payload) == "pixels|A");

        CONJURE_REQUIRE_OK(pipeline.fileSystem->write_file("assets/shared.cs", bytes_of("BB")));
        CONJURE_REQUIRE_OK(fixture.watcher.scan_now());
        CONJURE_REQUIRE_OK(fixture.watcher.scan_now());
        fixture.controller.update_sources(".cs");
        CHECK(fixture.controller.last_report().changesSeen == 1);
        CHECK(text_of(pipeline.cache().read(fixture.texture).value().payload) == "pixels|A");
    }

    TEST_CASE("hot_reload - a modified leaf is reloaded with a new pointer and version, dependents see it") {
        reload_fixture fixture = {};
        const test_asset *oldTexture = fixture.textureHandle.get<test_asset>();
        const test_asset *oldMaterial = fixture.materialHandle.get<test_asset>();
        const test_asset *oldConsumer = fixture.consumerHandle.get<test_asset>();
        REQUIRE(oldTexture != nullptr);

        fixture.pipeline.write_source("texture.ta", "pixels v2");
        const u32 reloads = fixture.tick();
        CHECK(reloads == 1);
        CHECK(fixture.controller.last_report().changesSeen == 1);
        CHECK(fixture.controller.last_report().sourcesReimported == 1);
        CHECK(fixture.controller.last_report().reloaded == std::vector<asset_id>{fixture.texture});

        CHECK(fixture.textureHandle.get<test_asset>() != oldTexture);
        CHECK(fixture.textureHandle.get<test_asset>()->content == "pixels v2");
        CHECK(fixture.textureHandle.version() == 2);
        CHECK(fixture.count(asset_event_kind::RELOADED, fixture.texture) == 1);

        // Unflagged dependents keep their payload and observe the new version through their refs.
        CHECK(fixture.materialHandle.get<test_asset>() == oldMaterial);
        CHECK(fixture.consumerHandle.get<test_asset>() == oldConsumer);
        CHECK(fixture.materialHandle.version() == 1);
        const asset_ref<test_asset> textureRef = fixture.pipeline.manager->bind<test_asset>(fixture.texture);
        CHECK(textureRef.version() == 2);
        CHECK(fixture.events.size() == 1);
    }

    TEST_CASE("hot_reload - a flagged type is reloaded once, after its changed dependency") {
        pipeline_fixture pipeline(0, asset_type_flags::RELOAD_WITH_DEPENDENCIES);
        polling_file_watcher watcher(*pipeline.fileSystem, pipeline.jobs, 0.0);
        hot_reload_controller controller(*pipeline.database, *pipeline.manager, watcher, pipeline.jobs);
        pipeline.write_source("texture.ta", "pixels v1");
        pipeline.write_source("material.ta", "dep-path texture.ta\nshiny");
        pipeline.write_source("consumer.ta", "dep-path material.ta\nconsumer");
        pipeline.scan_and_import();
        const asset_id texture = pipeline.id_of("texture.ta");
        const asset_id material = pipeline.id_of("material.ta");
        const asset_id consumer = pipeline.id_of("consumer.ta");
        watcher.add_root("assets");
        CONJURE_REQUIRE_OK(watcher.snapshot());
        asset_handle consumerHandle = pipeline.manager->load(consumer);
        pipeline.manager->flush();
        std::vector<asset_id> reloaded = {};
        static_cast<void>(pipeline.manager->subscribe([&reloaded](const asset_event &event) {
            if (event.kind == asset_event_kind::RELOADED) {
                reloaded.push_back(event.id);
            }
        }));

        pipeline.write_source("texture.ta", "pixels v2");
        CONJURE_REQUIRE_OK(watcher.scan_now());
        CONJURE_REQUIRE_OK(watcher.scan_now());
        controller.update();
        CHECK(controller.reloads_this_frame() == 3);
        pipeline.manager->flush();
        REQUIRE(reloaded.size() == 3);
        CHECK(reloaded[0] == texture);
        CHECK(reloaded[1] == material);
        CHECK(reloaded[2] == consumer);
        CHECK(pipeline.manager->state_of(material) == asset_state::LOADED);
        CHECK(pipeline.manager->bind<test_asset>(material).version() == 2);

        // Nothing changed: nothing reloads.
        controller.update();
        pipeline.manager->flush();
        CHECK(controller.reloads_this_frame() == 0);
        CHECK(reloaded.size() == 3);
    }

    TEST_CASE("hot_reload - a settings change in the meta re-imports and reloads the owner") {
        reload_fixture fixture = {};
        asset_meta meta = fixture.pipeline.database->read_meta(fixture.texture).value();
        meta.settings = core::json::object({{"upper", true}});
        CONJURE_REQUIRE_OK(write_asset_meta(*fixture.pipeline.fileSystem, "assets/texture.ta.meta", meta));
        CHECK(fixture.tick() == 1);
        CHECK(fixture.textureHandle.get<test_asset>()->content == "PIXELS V1");
        CHECK(fixture.count(asset_event_kind::RELOADED, fixture.texture) == 1);
    }

    TEST_CASE("hot_reload - a side-file change reloads every owner") {
        reload_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.pipeline.fileSystem->write_file("assets/shared.bin", bytes_of("A")));
        fixture.pipeline.write_source("texture.ta", "side shared.bin\npixels");
        fixture.pipeline.write_source("other.ta", "side shared.bin\nother");
        fixture.pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id other = fixture.pipeline.id_of("other.ta");
        asset_handle otherHandle = fixture.pipeline.manager->load(other);
        fixture.pipeline.manager->reload(fixture.texture);
        fixture.pipeline.manager->flush();
        fixture.events.clear();
        CHECK(fixture.textureHandle.get<test_asset>()->content == "pixels|A");

        CONJURE_REQUIRE_OK(fixture.pipeline.fileSystem->write_file("assets/shared.bin", bytes_of("B")));
        const u32 reloads = fixture.tick();
        CHECK(reloads == 2);
        CHECK(fixture.textureHandle.get<test_asset>()->content == "pixels|B");
        CHECK(otherHandle.get<test_asset>()->content == "other|B");
        CHECK(fixture.count(asset_event_kind::RELOADED, fixture.texture) == 1);
        CHECK(fixture.count(asset_event_kind::RELOADED, other) == 1);
    }

    TEST_CASE("hot_reload - a side-file change leaves a mount over another file system alone") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        // A read-only mount over a file system of its own, as the engine's content is; this one has the same root
        // path as the watched one and a side file of the same name. Every file of it has its committed meta.
        core::vfs::memory_file_system content = {};
        CONJURE_REQUIRE_OK(content.write_file("assets/shared.bin", bytes_of("E")));
        CONJURE_REQUIRE_OK(content.write_file("assets/vendored.ta", bytes_of("side shared.bin\nvendored")));
        asset_meta meta = {};
        meta.id = test_id(1);
        meta.importerId = std::string(test_importer::ID);
        meta.importerVersion = 1;
        CONJURE_REQUIRE_OK(write_asset_meta(content, "assets/vendored.ta.meta", meta));
        meta.id = test_id(2);
        CONJURE_REQUIRE_OK(write_asset_meta(content, "assets/shared.bin.meta", meta));
        CONJURE_REQUIRE_OK(fixture.pipeline.database->add_mount("vendor", "assets", content, true));
        CONJURE_REQUIRE_OK(fixture.pipeline.fileSystem->write_file("assets/shared.bin", bytes_of("A")));
        fixture.pipeline.write_source("texture.ta", "side shared.bin\npixels");
        fixture.pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        REQUIRE(fixture.pipeline.database->find_by_path("vendor://vendored.ta") == test_id(1));
        asset_handle vendored = fixture.pipeline.manager->load(test_id(1));
        fixture.pipeline.manager->reload(fixture.texture);
        fixture.pipeline.manager->flush();
        REQUIRE(vendored.state() == asset_state::LOADED);
        CHECK(vendored.get<test_asset>()->content == "vendored|E");
        fixture.events.clear();

        CONJURE_REQUIRE_OK(fixture.pipeline.fileSystem->write_file("assets/shared.bin", bytes_of("B")));
        CHECK(fixture.tick() == 1);
        CHECK(fixture.controller.last_report().sourcesReimported == 1);
        CHECK(fixture.textureHandle.get<test_asset>()->content == "pixels|B");
        CHECK(fixture.count(asset_event_kind::RELOADED, fixture.texture) == 1);
        CHECK(fixture.count(asset_event_kind::RELOADED, test_id(1)) == 0);
        CHECK(vendored.get<test_asset>()->content == "vendored|E");
    }

    TEST_CASE("hot_reload - a file added under the root path of a mount over another file system is not its asset") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        // A read-only mount over a file system of its own, rooted where the watched file system has a folder no
        // project mount covers. A file the project adds there is not the mount's asset.
        core::vfs::memory_file_system content = {};
        CONJURE_REQUIRE_OK(content.write_file("extra/vendored.ta", bytes_of("vendored")));
        asset_meta meta = {};
        meta.id = test_id(1);
        meta.importerId = std::string(test_importer::ID);
        meta.importerVersion = 1;
        CONJURE_REQUIRE_OK(write_asset_meta(content, "extra/vendored.ta.meta", meta));
        CONJURE_REQUIRE_OK(fixture.pipeline.database->add_mount("vendor", "extra", content, true));
        fixture.pipeline.scan_and_import();
        REQUIRE(fixture.pipeline.database->find_by_path("vendor://vendored.ta") == test_id(1));
        CONJURE_REQUIRE_OK(fixture.pipeline.fileSystem->write_file("extra/notes.txt", bytes_of("notes")));
        fixture.watcher.add_root("extra");
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        fixture.events.clear();

        CONJURE_REQUIRE_OK(fixture.pipeline.fileSystem->write_file("extra/vendored.ta", bytes_of("project")));
        CHECK(fixture.tick() == 0);
        CHECK(fixture.controller.last_report().sourcesReimported == 0);
        CHECK(fixture.events.empty());
        CHECK(logs.count(core::log_level::WARN) == 0);
        const core::result<std::string> kept = content.read_text_file("extra/vendored.ta");
        CONJURE_REQUIRE_OK(kept);
        CHECK(kept.value() == "vendored");
    }

    TEST_CASE("hot_reload - removing a source keeps the payload loaded and marks the record MISSING_SOURCE") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        fixture.pipeline.write_source("spare.ta", "spare");
        fixture.pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id spare = fixture.pipeline.id_of("spare.ta");
        const test_asset *old = fixture.textureHandle.get<test_asset>();

        CONJURE_REQUIRE_OK(fixture.pipeline.fileSystem->remove("assets/texture.ta"));
        CONJURE_REQUIRE_OK(fixture.pipeline.fileSystem->remove("assets/spare.ta"));
        CHECK(fixture.tick() == 0);
        CHECK(fixture.textureHandle.state() == asset_state::LOADED);
        CHECK(fixture.textureHandle.get<test_asset>() == old);
        CHECK(fixture.events.empty());

        // Design 3.7 / section 6: REMOVED -> MISSING_SOURCE without waiting for a scan(); a fresh
        // load fails NOT_FOUND while the resident payload is untouched.
        CHECK(fixture.pipeline.database->find(fixture.texture)->status == asset_record_status::MISSING_SOURCE);
        CHECK(fixture.pipeline.database->find(spare)->status == asset_record_status::MISSING_SOURCE);
        CONJURE_CHECK_ERROR(fixture.pipeline.manager->load_blocking(spare), assets_error::NOT_FOUND);
        fixture.pipeline.manager->reload(fixture.texture);
        fixture.pipeline.manager->flush();
        CHECK(fixture.textureHandle.get<test_asset>() == old);
        CHECK(fixture.count(asset_event_kind::RELOAD_FAILED, fixture.texture) == 1);

        // The file comes back: the record returns to service and reloads with the new content.
        fixture.pipeline.write_source("texture.ta", "pixels back");
        CHECK(fixture.tick() == 1);
        CHECK(fixture.pipeline.database->find(fixture.texture)->status == asset_record_status::OK);
        CHECK(fixture.textureHandle.get<test_asset>()->content == "pixels back");
        CHECK(fixture.count(asset_event_kind::RELOADED, fixture.texture) == 1);
    }

    TEST_CASE("regression - A9-3 restoring a source retries its missing owner and surviving children exactly once") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        pipeline_fixture &pipeline = fixture.pipeline;
        asset_manager &manager = *pipeline.manager;
        constexpr std::string_view ORIGINAL = "sub Body\nsub Head\nrobot";
        pipeline.write_source("robot.ta", ORIGINAL);
        pipeline.write_source("spare.ta", "spare");
        pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id robot = pipeline.id_of("robot.ta");
        const asset_id body = pipeline.id_of("robot.ta#Body");
        const asset_id head = pipeline.id_of("robot.ta#Head");
        const asset_id spare = pipeline.id_of("spare.ta");

        // Keep the sidecars and cached blobs. A first request while the source is absent fails even with a cache.
        CONJURE_REQUIRE_OK(pipeline.fileSystem->remove("assets/robot.ta"));
        CONJURE_REQUIRE_OK(pipeline.fileSystem->remove("assets/spare.ta"));
        REQUIRE(fixture.tick() == 0);
        const asset_handle ownerHandle = manager.load(robot);
        const asset_handle bodyHandle = manager.load(body);
        const asset_handle headHandle = manager.load(head);
        const asset_handle spareHandle = manager.load(spare);
        manager.flush();
        for (const asset_id &id : std::array{robot, body, head, spare}) {
            REQUIRE(pipeline.database->status_of(id) == asset_record_status::MISSING_SOURCE);
            REQUIRE(manager.state_of(id) == asset_state::FAILED);
            CHECK(CONJURE_REQUIRE_NOT_NULL(manager.last_error(id)).is(assets_error::NOT_FOUND));
            CHECK(fixture.count(asset_event_kind::FAILED, id) == 1);
        }
        u32 expectedErrors = 4;
        const auto checkQuiet = [&]() {
            fixture.events.clear();
            for (u32 frame = 0; frame < 2; ++frame) {
                CAPTURE(frame);
                CHECK(fixture.tick() == 0);
                CHECK(fixture.controller.last_report().sourcesReimported == 0);
                CHECK(fixture.events.empty());
                CHECK(logs.count(core::log_level::ERR) == expectedErrors);
            }
        };
        checkQuiet();

        std::string expected = "robot";
        bool droppedHead = false;
        SUBCASE("identical owner and child hashes") {
            pipeline.write_source("robot.ta", ORIGINAL);
        }
        SUBCASE("changed hashes do not schedule duplicate retries") {
            pipeline.write_source("robot.ta", "sub Body\nsub Head\nrobot v2");
            expected = "robot v2";
        }
        SUBCASE("a dropped child has no record to retry") {
            pipeline.write_source("robot.ta", "sub Body\nrobot");
            droppedHead = true;
        }
        SUBCASE("a failed restoration followed by the original bytes") {
            pipeline.write_source("robot.ta", "fail\nbroken");
            ++expectedErrors;
            CHECK(fixture.tick() == 0);
            CHECK(pipeline.database->status_of(robot) == asset_record_status::IMPORT_FAILED);
            CHECK(ownerHandle.state() == asset_state::FAILED);
            CHECK(bodyHandle.state() == asset_state::FAILED);
            CHECK(headHandle.state() == asset_state::FAILED);
            CHECK(fixture.events.empty());
            checkQuiet();
            pipeline.write_source("robot.ta", ORIGINAL);
        }

        const u32 retries = droppedHead ? 2u : 3u;
        CHECK(fixture.tick() == retries);
        CHECK(fixture.controller.last_report().sourcesReimported == 1);
        CHECK(fixture.events.size() == retries);
        CHECK(fixture.count(asset_event_kind::LOADED, robot) == 1);
        CHECK(fixture.count(asset_event_kind::LOADED, body) == 1);
        CHECK(ownerHandle.state() == asset_state::LOADED);
        CHECK(bodyHandle.state() == asset_state::LOADED);
        CHECK(CONJURE_REQUIRE_NOT_NULL(ownerHandle.get<test_asset>()).content == expected);
        CHECK(CONJURE_REQUIRE_NOT_NULL(bodyHandle.get<test_asset>()).content == "Body:" + expected);
        if (droppedHead) {
            CHECK_FALSE(pipeline.database->contains(head));
            CHECK(headHandle.state() == asset_state::FAILED);
        } else {
            CHECK(fixture.count(asset_event_kind::LOADED, head) == 1);
            CHECK(headHandle.state() == asset_state::LOADED);
            CHECK(CONJURE_REQUIRE_NOT_NULL(headHandle.get<test_asset>()).content == "Head:" + expected);
        }
        CHECK(spareHandle.state() == asset_state::FAILED);
        CHECK(CONJURE_REQUIRE_NOT_NULL(manager.last_error(spare)).is(assets_error::NOT_FOUND));
        checkQuiet();
    }

    TEST_CASE("regression - an importer change in the meta is honoured by hot reload") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        const test_asset *old = fixture.textureHandle.get<test_asset>();

        // Switch to an importer that fails: the re-import runs it (and fails), the record says so.
        asset_meta meta = fixture.pipeline.database->read_meta(fixture.texture).value();
        meta.importerId = std::string(failing_importer::ID);
        CONJURE_REQUIRE_OK(write_asset_meta(*fixture.pipeline.fileSystem, "assets/texture.ta.meta", meta));
        CHECK(fixture.tick() == 0);
        std::optional<asset_record> record = fixture.pipeline.database->find(fixture.texture);
        REQUIRE(record.has_value());
        CHECK(record->status == asset_record_status::IMPORT_FAILED);
        CHECK(record->importerId == failing_importer::ID);
        CHECK(fixture.textureHandle.get<test_asset>() == old);
        CHECK(logs.contains(core::log_level::ERR, "failing importer refused"));

        // An importer nobody registered: NO_IMPORTER, browsable but not loadable.
        meta.importerId = "conjure.test.nope";
        CONJURE_REQUIRE_OK(write_asset_meta(*fixture.pipeline.fileSystem, "assets/texture.ta.meta", meta));
        CHECK(fixture.tick() == 0);
        record = fixture.pipeline.database->find(fixture.texture);
        CHECK(record->status == asset_record_status::NO_IMPORTER);
        CHECK(record->importerId == "conjure.test.nope");
        CHECK(fixture.textureHandle.get<test_asset>() == old);

        // Back to the real importer with a settings change: the owner re-imports and reloads.
        meta.importerId = std::string(test_importer::ID);
        meta.settings = core::json::object({{"upper", true}});
        CONJURE_REQUIRE_OK(write_asset_meta(*fixture.pipeline.fileSystem, "assets/texture.ta.meta", meta));
        CHECK(fixture.tick() == 1);
        record = fixture.pipeline.database->find(fixture.texture);
        CHECK(record->status == asset_record_status::OK);
        CHECK(record->importerId == test_importer::ID);
        CHECK(fixture.textureHandle.get<test_asset>()->content == "PIXELS V1");
    }

    TEST_CASE("regression - a file that no importer reads is saved without a word and without an import") {
        // Each save logged "import of robot.bin skipped", though nothing went wrong and there is nothing to do
        // about it.
        reload_fixture fixture = {};
        asset_database &database = *fixture.pipeline.database;
        const conjure::testing::log_capture logs = {};
        const auto record_of = [&](std::string_view name) {
            return database.find(fixture.pipeline.id_of(name)).value();
        };

        SUBCASE("a side file of a model") {
            fixture.pipeline.write_source("robot.bin", "mesh");
            fixture.pipeline.write_source("robot.ta", "side robot.bin\nrobot");
            fixture.pipeline.scan_and_import();
            CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
            const asset_record before = record_of("robot.bin");
            REQUIRE(before.status == asset_record_status::NO_IMPORTER);

            fixture.pipeline.write_source("robot.bin", "mesh, edited");
            fixture.tick();
            CHECK(fixture.controller.last_report().sourcesReimported == 1);
            const asset_record after = record_of("robot.bin");
            CHECK(after.status == asset_record_status::NO_IMPORTER);
            CHECK(after.sourceSize == 12);
            CHECK(after.sourceWriteTime != before.sourceWriteTime);
            CHECK(after.sourceHash != before.sourceHash);
            CHECK(after.sourceHash != 0);
            CHECK(
              text_of(fixture.pipeline.cache().read(fixture.pipeline.id_of("robot.ta")).value().payload) ==
              "robot|mesh, edited"
            );
            CHECK(fixture.tick() == 0);
            CHECK(fixture.controller.last_report().sourcesReimported == 0);
        }
        SUBCASE("a file on its own, new and then saved") {
            fixture.pipeline.write_source("notes.xyz", "to do");
            fixture.tick();
            CHECK(record_of("notes.xyz").status == asset_record_status::NO_IMPORTER);
            fixture.pipeline.write_source("notes.xyz", "to do: nothing");
            fixture.tick();
            CHECK(record_of("notes.xyz").sourceSize == 14);
            CHECK(fixture.controller.last_report().sourcesReimported == 0);
            // The record is the file's: the next scan has no reason to read it again.
            CHECK(database.scan().value().hashed == 0);
        }
        SUBCASE("a large one, which the next scan hashes") {
            fixture.pipeline.write_source("intro.xyz", "short");
            fixture.pipeline.scan_and_import();
            CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
            fixture.pipeline.write_source("intro.xyz", std::string(16 * 1024 * 1024 + 1, 'x'));
            fixture.tick();
            CHECK(record_of("intro.xyz").sourceSize == 16 * 1024 * 1024 + 1);
            CHECK(record_of("intro.xyz").sourceHash == 0);
            CHECK(database.scan().value().hashed == 1);
            CHECK(record_of("intro.xyz").sourceHash != 0);
        }
        SUBCASE("one whose importer was registered since is imported") {
            fixture.pipeline.write_source("late.alt", "early");
            fixture.pipeline.scan_and_import();
            CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
            REQUIRE(record_of("late.alt").status == asset_record_status::NO_IMPORTER);
            CONJURE_REQUIRE_OK(
              fixture.pipeline.importers.register_importer(std::make_unique<alternate_text_importer>())
            );
            fixture.pipeline.write_source("late.alt", "saved");
            fixture.tick();
            CHECK(fixture.controller.last_report().sourcesReimported == 1);
            CHECK(record_of("late.alt").status == asset_record_status::OK);
            CHECK(record_of("late.alt").importerId == alternate_text_importer::ID);
            CHECK(
              text_of(fixture.pipeline.cache().read(fixture.pipeline.id_of("late.alt")).value().payload) == "saved"
            );
            // The .meta that was written for it asks for nothing more.
            fixture.tick();
            CHECK(fixture.controller.last_report().sourcesReimported == 0);
        }
        CHECK(logs.count(core::log_level::WARN) == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - F756 a file the editor rescues into .conjure is not taken for an asset") {
        reload_fixture fixture = {};
        const usize records = fixture.pipeline.database->record_count();
        fixture.pipeline.write_source(".conjure/recovered/texture.ta", "pixels v0");
        fixture.tick();
        CHECK(fixture.pipeline.database->record_count() == records);
        CHECK_FALSE(fixture.pipeline.fileSystem->exists("assets/.conjure/recovered/texture.ta.meta"));
        CHECK(fixture.controller.last_report().sourcesReimported == 0);
    }

    TEST_CASE("hot_reload - a saved file whose .meta names an importer that is not registered says so") {
        reload_fixture fixture = {};
        fixture.pipeline.write_source("level.xyz", "one");
        CONJURE_REQUIRE_OK(fixture.pipeline.database->scan());
        const asset_id level = fixture.pipeline.id_of("level.xyz");
        asset_meta meta = fixture.pipeline.database->read_meta(level).value();
        meta.importerId = "conjure.test.missing_plugin";
        CONJURE_REQUIRE_OK(write_asset_meta(*fixture.pipeline.fileSystem, "assets/level.xyz.meta", meta));
        CONJURE_REQUIRE_OK(fixture.pipeline.database->scan());
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());

        const conjure::testing::log_capture logs = {};
        fixture.pipeline.write_source("level.xyz", "another");
        fixture.tick();
        CHECK(fixture.pipeline.database->status_of(level) == std::optional(asset_record_status::NO_IMPORTER));
        CHECK(logs.contains(core::log_level::WARN, "importer 'conjure.test.missing_plugin' named by the meta"));
    }

    TEST_CASE("regression - an importer switch through write_meta re-imports even at the same version") {
        reload_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.pipeline.importers.register_importer(std::make_unique<alternate_text_importer>()));
        asset_meta meta = fixture.pipeline.database->read_meta(fixture.texture).value();
        meta.importerId = std::string(alternate_text_importer::ID);
        CONJURE_REQUIRE_OK(fixture.pipeline.database->write_meta(fixture.texture, meta));

        // Version, settings and source are what the blob was built from; the switch alone makes it
        // stale, so import_stale and a cook see it as well as hot reload.
        CHECK(fixture.pipeline.database->stale_ids() == std::vector<asset_id>{fixture.texture});
        fixture.tick();
        CHECK(fixture.controller.last_report().sourcesReimported == 1);
        const std::optional<asset_record> record = fixture.pipeline.database->find(fixture.texture);
        REQUIRE(record.has_value());
        CHECK(record->status == asset_record_status::OK);
        CHECK(record->importerId == alternate_text_importer::ID);
        CHECK(fixture.pipeline.database->stale_ids().empty());

        // The import cleared the switch: nothing re-imports again.
        fixture.tick();
        CHECK(fixture.controller.last_report().sourcesReimported == 0);
    }

    TEST_CASE("regression - an importer switch made while the editor was closed is re-imported at startup") {
        // Startup is scan() + import_stale(): the scan compares the meta with the previous record.
        reload_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.pipeline.importers.register_importer(std::make_unique<alternate_text_importer>()));
        asset_meta meta = fixture.pipeline.database->read_meta(fixture.texture).value();
        meta.importerId = std::string(alternate_text_importer::ID);
        CONJURE_REQUIRE_OK(write_asset_meta(*fixture.pipeline.fileSystem, "assets/texture.ta.meta", meta));

        core::result<scan_report> scanned = fixture.pipeline.database->scan();
        CONJURE_REQUIRE_OK(scanned);
        CHECK(scanned.value().stale == std::vector<asset_id>{fixture.texture});
        core::result<import_report> imported = fixture.pipeline.database->import_stale(fixture.pipeline.jobs);
        CONJURE_REQUIRE_OK(imported);
        CHECK(imported.value().sourcesImported == 1);
        CHECK(fixture.pipeline.database->stale_ids().empty());
    }

    TEST_CASE("regression - a source changed while its slot is LOADING is reloaded once the load finishes [parallel]") {
        pipeline_fixture pipeline(4, asset_type_flags::NONE);
        polling_file_watcher watcher(*pipeline.fileSystem, pipeline.jobs, 0.0);
        hot_reload_controller controller(*pipeline.database, *pipeline.manager, watcher, pipeline.jobs);
        pipeline.write_source("slow.ta", "v1");
        pipeline.scan_and_import();
        const asset_id slow = pipeline.id_of("slow.ta");
        watcher.add_root("assets");
        CONJURE_REQUIRE_OK(watcher.snapshot());
        std::vector<asset_event_kind> kinds = {};
        static_cast<void>(pipeline.manager->subscribe([&kinds](const asset_event &event) {
            kinds.push_back(event.kind);
        }));

        // The load job reads the v1 blob and parks in load_cpu; the source then changes.
        controls().blockLoadCpu = true;
        asset_handle handle = pipeline.manager->load(slow);
        pipeline.manager->update();
        while (controls().loadCpuCalls.load() == 0) {
            std::this_thread::yield();
        }
        REQUIRE(handle.state() == asset_state::LOADING);
        pipeline.write_source("slow.ta", "v2");
        CONJURE_REQUIRE_OK(watcher.scan_now());
        CONJURE_REQUIRE_OK(watcher.scan_now());
        controller.update();
        CHECK(controller.last_report().sourcesReimported == 1);
        CHECK(controller.reloads_this_frame() == 0);
        CHECK(controller.last_report().deferred == std::vector<asset_id>{slow});
        CHECK(controller.deferred_count() == 1);

        controls().blockLoadCpu = false;
        pipeline.manager->flush();
        REQUIRE(handle.state() == asset_state::LOADED);
        CHECK(handle.get<test_asset>()->content == "v1");   // the blob read before the change

        controller.update();
        CHECK(controller.reloads_this_frame() == 1);
        CHECK(controller.last_report().reloaded == std::vector<asset_id>{slow});
        CHECK(controller.deferred_count() == 0);
        pipeline.manager->flush();
        CHECK(handle.get<test_asset>()->content == "v2");
        CHECK(handle.version() == 2);
        CHECK(kinds == std::vector<asset_event_kind>{asset_event_kind::LOADED, asset_event_kind::RELOADED});

        controller.update();
        CHECK(controller.reloads_this_frame() == 0);
    }

    TEST_CASE("regression - a source changed while its slot is LOADING is loaded again when that load fails "
              "[parallel]") {
        pipeline_fixture pipeline(4, asset_type_flags::NONE);
        polling_file_watcher watcher(*pipeline.fileSystem, pipeline.jobs, 0.0);
        hot_reload_controller controller(*pipeline.database, *pipeline.manager, watcher, pipeline.jobs);
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        pipeline.write_source("slow.ta", "v1");
        pipeline.scan_and_import();
        const asset_id slow = pipeline.id_of("slow.ta");
        watcher.add_root("assets");
        CONJURE_REQUIRE_OK(watcher.snapshot());
        const auto frame = [&watcher, &controller] {
            CONJURE_REQUIRE_OK(watcher.scan_now());
            CONJURE_REQUIRE_OK(watcher.scan_now());
            controller.update();
        };

        // The load job parks in load_cpu with the v1 payload; the source then changes and is imported.
        controls().blockLoadCpu = true;
        asset_handle handle = pipeline.manager->load(slow);
        pipeline.manager->update();
        REQUIRE(conjure::testing::spin_until_polls([] {
            return controls().loadCpuCalls.load() != 0;
        }));
        REQUIRE(handle.state() == asset_state::LOADING);
        pipeline.write_source("slow.ta", "v2");
        frame();
        REQUIRE(controller.deferred_count() == 1);

        bool sourceGone = false;
        bool newerLoads = true;
        SUBCASE("what is cached now loads") {}
        SUBCASE("what is cached now fails too: it was tried once") {
            newerLoads = false;
        }
        SUBCASE("the source is gone by then: there is nothing newer to try") {
            CONJURE_REQUIRE_OK(pipeline.fileSystem->remove("assets/slow.ta"));
            CONJURE_REQUIRE_OK(pipeline.fileSystem->remove("assets/slow.ta.meta"));
            frame();
            REQUIRE(pipeline.database->status_of(slow) == std::optional(asset_record_status::MISSING_SOURCE));
            sourceGone = true;
        }
        CAPTURE(sourceGone);
        CAPTURE(newerLoads);

        // The load that was in flight fails for what it read before the change.
        controls().failLoadCpu = true;
        controls().blockLoadCpu = false;
        pipeline.manager->flush();
        controls().failLoadCpu = !newerLoads;
        REQUIRE(handle.state() == asset_state::FAILED);
        const u32 loadsBefore = controls().loadCpuCalls.load();

        const std::vector<asset_id> retried = sourceGone ? std::vector<asset_id>{} : std::vector<asset_id>{slow};
        frame();
        CHECK(controller.reloads_this_frame() == retried.size());
        CHECK(controller.last_report().reloaded == retried);
        CHECK(controller.deferred_count() == 0);
        pipeline.manager->flush();
        CHECK(controls().loadCpuCalls.load() == loadsBefore + (sourceGone ? 0u : 1u));
        if (!sourceGone && newerLoads) {
            REQUIRE(handle.state() == asset_state::LOADED);
            CHECK(handle.get<test_asset>()->content == "v2");
        } else {
            CHECK(handle.state() == asset_state::FAILED);
        }

        // Tried once: nothing more happens to it in the frames that follow.
        for (u32 later = 0; later < 3; ++later) {
            CAPTURE(later);
            frame();
            CHECK(controller.reloads_this_frame() == 0);
            pipeline.manager->flush();
        }
        CHECK(controls().loadCpuCalls.load() == loadsBefore + (sourceGone ? 0u : 1u));
    }

    TEST_CASE("regression - a load that reads a missing source just before it returns is retried once it fails "
              "[parallel]") {
        enum class comes_back : u8 { AS_IT_WAS, BROKEN, MOVED };
        comes_back how = comes_back::AS_IT_WAS;
        SUBCASE("the source returns as it was") {}
        SUBCASE("the source returns with content that cannot be imported") {
            how = comes_back::BROKEN;
        }
        SUBCASE("the source returns under another name, moved with its meta") {
            how = comes_back::MOVED;
        }

        in_flight_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        pipeline_fixture &pipeline = fixture.pipeline;
        asset_manager &manager = *pipeline.manager;
        const hot_reload_controller &controller = fixture.controller;
        pipeline.write_source("robot.ta", "sub Body\nrobot");
        pipeline.write_source("spare.ta", "spare");
        pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id robot = pipeline.id_of("robot.ta");
        const asset_id body = pipeline.id_of("robot.ta#Body");
        const asset_id spare = pipeline.id_of("spare.ta");
        core::result<std::vector<std::byte>> meta = pipeline.fileSystem->read_file("assets/robot.ta.meta");
        CONJURE_REQUIRE_OK(meta);

        // Two sources go away (another branch is checked out, or a mover is half done).
        CONJURE_REQUIRE_OK(pipeline.fileSystem->remove("assets/robot.ta"));
        CONJURE_REQUIRE_OK(pipeline.fileSystem->remove("assets/spare.ta"));
        if (how == comes_back::MOVED) {
            CONJURE_REQUIRE_OK(pipeline.fileSystem->remove("assets/robot.ta.meta"));
        }
        fixture.frame();
        REQUIRE(pipeline.database->status_of(robot) == std::optional(asset_record_status::MISSING_SOURCE));
        REQUIRE(pipeline.database->status_of(spare) == std::optional(asset_record_status::MISSING_SOURCE));

        // Three loads are dispatched while the worker is held and run when it is released: their jobs read the
        // records while the sources are away, and the results wait for the manager's next update.
        REQUIRE(fixture.hold_worker());
        const asset_handle robotHandle = manager.load(robot);
        const asset_handle bodyHandle = manager.load(body);
        const asset_handle spareHandle = manager.load(spare);
        manager.update();
        fixture.release_worker();
        for (const asset_id &id : std::array{robot, body, spare}) {
            CAPTURE(id);
            REQUIRE(manager.state_of(id) == asset_state::LOADING);
        }

        // robot.ta comes back before that update. spare.ta stays away.
        std::string_view nowAt = "assets://robot.ta";
        if (how == comes_back::AS_IT_WAS) {
            pipeline.write_source("robot.ta", "sub Body\nrobot");
        } else if (how == comes_back::BROKEN) {
            pipeline.write_source("robot.ta", "fail\nbroken");
        } else {
            nowAt = "assets://moved/robot.ta";
            CONJURE_REQUIRE_OK(pipeline.fileSystem->create_directories("assets/moved"));
            CONJURE_REQUIRE_OK(pipeline.fileSystem->write_file("assets/moved/robot.ta.meta", meta.value()));
            CONJURE_REQUIRE_OK(pipeline.fileSystem->write_file("assets/moved/robot.ta", bytes_of("sub Body\nrobot")));
        }
        fixture.frame();
        const bool usable = how != comes_back::BROKEN;
        CHECK(pipeline.database->find_by_path(nowAt) == std::optional<asset_id>(robot));
        CHECK(
          pipeline.database->status_of(robot) ==
          std::optional(usable ? asset_record_status::OK : asset_record_status::IMPORT_FAILED)
        );
        CHECK(controller.reloads_this_frame() == 0);   // nothing has failed yet, and no payload changed
        CHECK(controller.deferred_count() == 0);       // so nothing waits to be reloaded either

        // The results arrive: every one of the three loads missed its source.
        manager.update();
        for (const asset_id &id : std::array{robot, body, spare}) {
            CAPTURE(id);
            REQUIRE(manager.state_of(id) == asset_state::FAILED);
            CHECK(CONJURE_REQUIRE_NOT_NULL(manager.last_error(id)).is(assets_error::NOT_FOUND));
        }

        // The two loads of the source that came back are tried again, once. Before, they stayed FAILED for the
        // session: nothing looks at a failed slot after the update in which its source returned.
        const u32 loadsBefore = controls().loadCpuCalls.load();
        fixture.frame();
        CHECK(controller.reloads_this_frame() == (usable ? 2u : 0u));
        const std::vector<asset_id> retried = usable ? std::vector<asset_id>{robot, body} : std::vector<asset_id>{};
        CHECK(controller.last_report().reloaded == retried);
        manager.flush();
        if (usable) {
            CHECK(robotHandle.state() == asset_state::LOADED);
            CHECK(bodyHandle.state() == asset_state::LOADED);
            CHECK(CONJURE_REQUIRE_NOT_NULL(robotHandle.get<test_asset>()).content == "robot");
            CHECK(CONJURE_REQUIRE_NOT_NULL(bodyHandle.get<test_asset>()).content == "Body:robot");
            CHECK(controls().loadCpuCalls.load() == loadsBefore + 2);
        } else {
            // What came back cannot be imported, so there is nothing to load: no retry, then or later.
            CHECK(robotHandle.state() == asset_state::FAILED);
            CHECK(bodyHandle.state() == asset_state::FAILED);
            CHECK(controls().loadCpuCalls.load() == loadsBefore);
        }

        // The source that is still away is not tried again, and nothing is tried twice.
        const u32 loadsAfter = controls().loadCpuCalls.load();
        for (u32 later = 0; later < 3; ++later) {
            CAPTURE(later);
            fixture.frame();
            manager.flush();
            CHECK(controller.reloads_this_frame() == 0);
            CHECK(controller.last_report().sourcesReimported == 0);
        }
        CHECK(controls().loadCpuCalls.load() == loadsAfter);
        CHECK(spareHandle.state() == asset_state::FAILED);
        CHECK(CONJURE_REQUIRE_NOT_NULL(manager.last_error(spare)).is(assets_error::NOT_FOUND));
    }

    TEST_CASE("hot_reload - a load still queued when its source returns runs once, whatever it ends in") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        pipeline_fixture &pipeline = fixture.pipeline;
        asset_manager &manager = *pipeline.manager;
        pipeline.write_source("prop.ta", "prop");
        CHECK(fixture.tick() == 0);
        const asset_id prop = pipeline.id_of("prop.ta");
        CONJURE_REQUIRE_OK(pipeline.fileSystem->remove("assets/prop.ta"));
        CHECK(fixture.tick() == 0);
        REQUIRE(pipeline.database->status_of(prop) == std::optional(asset_record_status::MISSING_SOURCE));

        bool loaderRefuses = false;
        SUBCASE("it loads") {}
        SUBCASE("the loader refuses the payload") {
            loaderRefuses = true;
        }
        controls().failLoadCpu.store(loaderRefuses, std::memory_order_release);
        const u32 loadsBefore = controls().loadCpuCalls.load();
        const asset_handle handle = manager.load(prop);
        REQUIRE(handle.state() == asset_state::QUEUED);

        // The source is back before the manager hands the load to a job, so the job reads a record that is OK.
        pipeline.write_source("prop.ta", "prop");
        CHECK(fixture.tick() == 0);
        CHECK(pipeline.database->status_of(prop) == std::optional(asset_record_status::OK));
        CHECK(handle.state() == (loaderRefuses ? asset_state::FAILED : asset_state::LOADED));
        CHECK(controls().loadCpuCalls.load() == loadsBefore + 1);

        // It read what is there now. A load that ended LOADED is not loaded again, and one that failed for
        // its payload is not retried: the retry is for a load that missed its source.
        for (u32 later = 0; later < 2; ++later) {
            CAPTURE(later);
            CHECK(fixture.tick() == 0);
        }
        CHECK(controls().loadCpuCalls.load() == loadsBefore + 1);
        CHECK(fixture.count(asset_event_kind::RELOADED, prop) == 0);
        CHECK(handle.state() == (loaderRefuses ? asset_state::FAILED : asset_state::LOADED));
    }

    TEST_CASE("hot_reload - a failed re-import keeps the old payload and the slot stays loaded") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        const test_asset *old = fixture.textureHandle.get<test_asset>();
        fixture.pipeline.write_source("texture.ta", "fail\nbroken");
        CHECK(fixture.tick() == 0);
        CHECK(fixture.textureHandle.state() == asset_state::LOADED);
        CHECK(fixture.textureHandle.get<test_asset>() == old);
        CHECK(fixture.pipeline.database->find(fixture.texture)->status == asset_record_status::IMPORT_FAILED);
        CHECK(logs.contains(core::log_level::ERR, "texture.ta"));

        // A failed reload (the blob is fine, the loader fails) fires RELOAD_FAILED and keeps the payload.
        fixture.pipeline.write_source("texture.ta", "pixels v3");
        controls().failLoadCpu = true;
        CHECK(fixture.tick() == 1);
        controls().failLoadCpu = false;
        CHECK(fixture.textureHandle.get<test_asset>() == old);
        CHECK(fixture.count(asset_event_kind::RELOAD_FAILED, fixture.texture) == 1);
        CHECK(fixture.count(asset_event_kind::RELOADED, fixture.texture) == 0);
    }

    TEST_CASE("hot_reload - a -> b -> c flagged chain reloads each exactly once, in order") {
        pipeline_fixture pipeline(0, asset_type_flags::RELOAD_WITH_DEPENDENCIES);
        polling_file_watcher watcher(*pipeline.fileSystem, pipeline.jobs, 0.0);
        hot_reload_controller controller(*pipeline.database, *pipeline.manager, watcher, pipeline.jobs);
        pipeline.write_source("a.ta", "a1");
        pipeline.write_source("b.ta", "dep-path a.ta\nb");
        pipeline.write_source("c.ta", "dep-path b.ta\ndep-path a.ta\nc");
        pipeline.scan_and_import();
        const asset_id a = pipeline.id_of("a.ta");
        const asset_id b = pipeline.id_of("b.ta");
        const asset_id c = pipeline.id_of("c.ta");
        watcher.add_root("assets");
        CONJURE_REQUIRE_OK(watcher.snapshot());
        asset_handle top = pipeline.manager->load(c);
        pipeline.manager->flush();
        std::vector<asset_id> reloaded = {};
        static_cast<void>(pipeline.manager->subscribe([&reloaded](const asset_event &event) {
            if (event.kind == asset_event_kind::RELOADED) {
                reloaded.push_back(event.id);
            }
        }));

        pipeline.write_source("a.ta", "a2");
        CONJURE_REQUIRE_OK(watcher.scan_now());
        CONJURE_REQUIRE_OK(watcher.scan_now());
        controller.update();
        CHECK(controller.last_report().reloaded == std::vector<asset_id>{a, b, c});
        pipeline.manager->flush();
        REQUIRE(reloaded.size() == 3);
        CHECK(reloaded == std::vector<asset_id>{a, b, c});
        CHECK(pipeline.manager->bind<test_asset>(a).get()->content == "a2");
    }

    // Two cases for a type whose dependents hold a copy of it (DEPENDENTS_HOLD_COPY): a car holds a wheel, and a
    // garage holds the car. The controller reloads only the wheel; the two around it follow when it publishes.
    TEST_CASE("hot_reload - a wheel reloaded after a change during its load takes the car and the garage along "
              "[parallel]") {
        pipeline_fixture pipeline(4, asset_type_flags::DEPENDENTS_HOLD_COPY);
        polling_file_watcher watcher(*pipeline.fileSystem, pipeline.jobs, 0.0);
        hot_reload_controller controller(*pipeline.database, *pipeline.manager, watcher, pipeline.jobs);
        asset_manager &manager = *pipeline.manager;
        pipeline.write_source("wheel.ta", "v1");
        pipeline.write_source("car.ta", "dep-path wheel.ta\ncar");
        pipeline.write_source("garage.ta", "dep-path car.ta\ngarage");
        pipeline.scan_and_import();
        const asset_id wheel = pipeline.id_of("wheel.ta");
        watcher.add_root("assets");
        CONJURE_REQUIRE_OK(watcher.snapshot());
        const asset_handle garageHandle = manager.load(pipeline.id_of("garage.ta"));
        manager.flush();
        const asset_handle carHandle = manager.make_handle(pipeline.id_of("car.ta"));
        const asset_handle wheelHandle = manager.make_handle(wheel);
        REQUIRE(garageHandle.state() == asset_state::LOADED);
        REQUIRE(carHandle.state() == asset_state::LOADED);
        REQUIRE(wheelHandle.state() == asset_state::LOADED);

        // The wheel's reload reads the v1 blob and parks in load_cpu; the source then changes.
        const u32 loadsBefore = controls().loadCpuCalls.load();
        controls().blockLoadCpu = true;
        manager.reload(wheel);
        manager.update();
        while (controls().loadCpuCalls.load() == loadsBefore) {
            std::this_thread::yield();
        }
        pipeline.write_source("wheel.ta", "v2");
        CONJURE_REQUIRE_OK(watcher.scan_now());
        CONJURE_REQUIRE_OK(watcher.scan_now());
        controller.update();
        REQUIRE(controller.last_report().deferred == std::vector<asset_id>{wheel});

        controls().blockLoadCpu = false;
        manager.flush();
        REQUIRE(wheelHandle.state() == asset_state::LOADED);
        REQUIRE(CONJURE_REQUIRE_NOT_NULL(wheelHandle.get<test_asset>()).content == "v1");
        REQUIRE(carHandle.state() == asset_state::LOADED);
        REQUIRE(garageHandle.state() == asset_state::LOADED);
        const u32 carBefore = carHandle.version();
        const u32 garageBefore = garageHandle.version();

        // The deferred reload brings the wheel's second version, and the two that hold a copy of the first follow.
        controller.update();
        CHECK(controller.last_report().reloaded == std::vector<asset_id>{wheel});
        manager.flush();
        CHECK(CONJURE_REQUIRE_NOT_NULL(wheelHandle.get<test_asset>()).content == "v2");
        CHECK(carHandle.version() == carBefore + 1);
        CHECK(garageHandle.version() == garageBefore + 1);
        CHECK(garageHandle.state() == asset_state::LOADED);
    }

    TEST_CASE("hot_reload - a wheel retried after its load missed the returning source takes the car and the garage "
              "along [parallel]") {
        in_flight_fixture fixture(asset_type_flags::DEPENDENTS_HOLD_COPY);
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        pipeline_fixture &pipeline = fixture.pipeline;
        asset_manager &manager = *pipeline.manager;
        pipeline.write_source("wheel.ta", "wheel");
        pipeline.write_source("car.ta", "dep-path wheel.ta\ncar");
        pipeline.write_source("garage.ta", "dep-path car.ta\ngarage");
        pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id wheel = pipeline.id_of("wheel.ta");

        // The wheel's source goes away, a load of the wheel reads the record without it, and the source returns
        // before that load's result arrives.
        CONJURE_REQUIRE_OK(pipeline.fileSystem->remove("assets/wheel.ta"));
        fixture.frame();
        REQUIRE(pipeline.database->status_of(wheel) == std::optional(asset_record_status::MISSING_SOURCE));
        REQUIRE(fixture.hold_worker());
        const asset_handle wheelHandle = manager.load(wheel);
        manager.update();
        fixture.release_worker();
        REQUIRE(wheelHandle.state() == asset_state::LOADING);
        pipeline.write_source("wheel.ta", "wheel");
        fixture.frame();

        // The garage and the car load around the wheel that failed.
        const asset_handle garageHandle = manager.load(pipeline.id_of("garage.ta"));
        manager.flush();
        const asset_handle carHandle = manager.make_handle(pipeline.id_of("car.ta"));
        REQUIRE(wheelHandle.state() == asset_state::FAILED);
        REQUIRE(is_terminal(carHandle.state()));
        REQUIRE(is_terminal(garageHandle.state()));
        const u32 carBefore = carHandle.version();
        const u32 garageBefore = garageHandle.version();

        // The controller tries the wheel once more, and the two around it load again with it.
        fixture.frame();
        CHECK(fixture.controller.last_report().reloaded == std::vector<asset_id>{wheel});
        manager.flush();
        CHECK(wheelHandle.state() == asset_state::LOADED);
        CHECK(carHandle.state() == asset_state::LOADED);
        CHECK(garageHandle.state() == asset_state::LOADED);
        CHECK(carHandle.version() > carBefore);
        CHECK(garageHandle.version() > garageBefore);
    }

    // A car whose new version failed on a prefab its new text names keeps its last version, and with it the list of
    // what that version holds. So nothing leads from the repaired prefab back to the car but the database.
    TEST_CASE("hot_reload - a car whose reload failed on what it newly holds follows when that is repaired "
              "[parallel]") {
        in_flight_fixture fixture(asset_type_flags::DEPENDENTS_HOLD_COPY);
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        pipeline_fixture &pipeline = fixture.pipeline;
        asset_manager &manager = *pipeline.manager;
        pipeline.write_source("wheel.ta", "wheel");
        pipeline.write_source("car.ta", "dep-path wheel.ta\ncar");
        pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id car = pipeline.id_of("car.ta");
        const asset_handle carHandle = manager.load(car);
        manager.flush();
        REQUIRE(carHandle.state() == asset_state::LOADED);
        const auto content = [&] {
            return CONJURE_REQUIRE_NOT_NULL(carHandle.get<test_asset>()).content;
        };

        SUBCASE("the two made a circle") {
            pipeline.write_source("trailer.ta", "dep-path car.ta\ntrailer");
            pipeline.write_source("car.ta", "dep-path trailer.ta\nlong car");
            fixture.frame();
            manager.flush();
            REQUIRE(carHandle.state() == asset_state::LOADED);
            REQUIRE(content() == "car");
            REQUIRE(manager.last_error(car) != nullptr);

            // The trailer no longer holds the car. Only the trailer's file changed, and its content with it: a
            // file that imports to the same bytes as before is no change, and nothing is asked again for it.
            pipeline.write_source("trailer.ta", "short trailer");
            fixture.frame();
            manager.flush();
            CHECK(carHandle.state() == asset_state::LOADED);
            CHECK(content() == "long car");
            CHECK(manager.last_error(car) == nullptr);
        }
        SUBCASE("what it newly holds could not be held") {
            pipeline.write_source("trailer.ta", std::string(UNHOLDABLE_CONTENT));
            pipeline.write_source("car.ta", "dep-path trailer.ta\nlong car");
            fixture.frame();
            manager.flush();
            REQUIRE(carHandle.state() == asset_state::LOADED);
            REQUIRE(content() == "car");
            REQUIRE(manager.last_error(car) != nullptr);

            pipeline.write_source("trailer.ta", "trailer");
            fixture.frame();
            manager.flush();
            CHECK(carHandle.state() == asset_state::LOADED);
            CHECK(content() == "long car");
            CHECK(manager.last_error(car) == nullptr);
        }
    }

    TEST_CASE("hot_reload - a car whose first load failed on what it holds is tried again when that is repaired "
              "[parallel]") {
        in_flight_fixture fixture(asset_type_flags::DEPENDENTS_HOLD_COPY);
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        pipeline_fixture &pipeline = fixture.pipeline;
        asset_manager &manager = *pipeline.manager;
        pipeline.write_source("trailer.ta", std::string(UNHOLDABLE_CONTENT));
        pipeline.write_source("car.ta", "dep-path trailer.ta\ncar");
        pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id car = pipeline.id_of("car.ta");
        const asset_handle carHandle = manager.load(car);
        manager.flush();
        REQUIRE(carHandle.state() == asset_state::FAILED);
        // Nothing holds the trailer once the car has failed, so its repair publishes nothing.
        static_cast<void>(manager.collect());

        pipeline.write_source("trailer.ta", "trailer");
        fixture.frame();
        manager.flush();
        CHECK(carHandle.state() == asset_state::LOADED);
    }

    TEST_CASE("hot_reload - a CACHE_MISS failure self-heals on the next update") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        fixture.pipeline.write_source("late.ta", "late");
        CONJURE_REQUIRE_OK(fixture.pipeline.database->scan());   // known to the database, never imported
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id late = fixture.pipeline.id_of("late.ta");
        asset_handle handle = fixture.pipeline.manager->load(late);
        fixture.pipeline.manager->flush();
        REQUIRE(handle.state() == asset_state::FAILED);
        CHECK(fixture.pipeline.manager->last_error(late)->is(assets_error::CACHE_MISS));

        fixture.controller.update();
        fixture.pipeline.manager->flush();
        CHECK(fixture.controller.last_report().sourcesReimported == 1);
        CHECK(fixture.controller.reloads_this_frame() == 1);
        CHECK(handle.state() == asset_state::LOADED);
        CHECK(handle.get<test_asset>()->content == "late");
    }

    TEST_CASE("hot_reload - a CACHE_MISS failure whose import fails is not re-imported on every update") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        fixture.pipeline.write_source("broken.ta", "fail\nbroken");
        CONJURE_REQUIRE_OK(fixture.pipeline.database->scan());   // known to the database, never imported
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id broken = fixture.pipeline.id_of("broken.ta");
        asset_handle handle = fixture.pipeline.manager->load(broken);
        fixture.pipeline.manager->flush();
        REQUIRE(handle.state() == asset_state::FAILED);
        CHECK(fixture.pipeline.manager->last_error(broken)->is(assets_error::CACHE_MISS));

        // The first update tries the repair, which fails: the record says so.
        fixture.controller.update();
        fixture.pipeline.manager->flush();
        CHECK(fixture.pipeline.database->find(broken)->status == asset_record_status::IMPORT_FAILED);
        CHECK(logs.count(core::log_level::ERR) == 1);
        const u32 loadCpuCalls = controls().loadCpuCalls.load();

        // Nothing changed since: no import, no retry, no log line, however many frames pass.
        for (u32 frame = 0; frame < 2; ++frame) {
            CAPTURE(frame);
            fixture.controller.update();
            fixture.pipeline.manager->flush();
            CHECK(fixture.controller.last_report().sourcesReimported == 0);
            CHECK(fixture.controller.reloads_this_frame() == 0);
            CHECK(logs.count(core::log_level::ERR) == 1);
            CHECK(controls().loadCpuCalls.load() == loadCpuCalls);
            CHECK(handle.state() == asset_state::FAILED);
        }

        // Fixing the source repairs the slot.
        fixture.pipeline.write_source("broken.ta", "fixed");
        fixture.tick();
        CHECK(handle.state() == asset_state::LOADED);
        REQUIRE(handle.get<test_asset>() != nullptr);
        CHECK(handle.get<test_asset>()->content == "fixed");
    }

    TEST_CASE("regression - A9-6 a blob with an intact header and damaged payload is re-imported on the next update") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        fixture.pipeline.write_source("late.ta", "late");
        fixture.pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id late = fixture.pipeline.id_of("late.ta");
        damage_cached_payload(fixture.pipeline, late);
        asset_handle handle = fixture.pipeline.manager->load(late);
        fixture.pipeline.manager->flush();
        REQUIRE(handle.state() == asset_state::FAILED);
        CHECK(fixture.pipeline.manager->last_error(late)->is(assets_error::CACHE_CORRUPT));

        fixture.controller.update();
        fixture.pipeline.manager->flush();
        CHECK(fixture.controller.last_report().sourcesReimported == 1);
        CHECK(fixture.controller.reloads_this_frame() == 1);
        CHECK(handle.state() == asset_state::LOADED);
        REQUIRE(handle.get<test_asset>() != nullptr);
        CHECK(handle.get<test_asset>()->content == "late");
    }

    TEST_CASE("regression - A9-6 a cached file that is damaged again after its repair is not rebuilt on every update") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        fixture.pipeline.write_source("late.ta", "late");
        fixture.pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id late = fixture.pipeline.id_of("late.ta");
        damage_cached_payload(fixture.pipeline, late);
        asset_handle handle = fixture.pipeline.manager->load(late);
        fixture.pipeline.manager->flush();
        REQUIRE(handle.state() == asset_state::FAILED);

        // The repair imports the source and asks for the load again. The disk gives bad bytes once more before
        // that load reads the new file.
        fixture.controller.update();
        CHECK(fixture.controller.last_report().sourcesReimported == 1);
        damage_cached_payload(fixture.pipeline, late);
        fixture.pipeline.manager->flush();
        REQUIRE(handle.state() == asset_state::FAILED);
        CHECK(fixture.pipeline.manager->last_error(late)->is(assets_error::CACHE_CORRUPT));

        // Nothing is imported for it again, however many frames pass.
        for (u32 frame = 0; frame < 2; ++frame) {
            CAPTURE(frame);
            fixture.controller.update();
            fixture.pipeline.manager->flush();
            CHECK(fixture.controller.last_report().sourcesReimported == 0);
            CHECK(fixture.controller.reloads_this_frame() == 0);
            CHECK(handle.state() == asset_state::FAILED);
        }

        // The source saved again is a new reason to import it and to try its file, also when the import writes
        // the payload it wrote before, so that no asset counts as changed.
        fixture.pipeline.write_source("late.ta", "late");
        fixture.tick();
        CHECK(fixture.controller.last_report().sourcesReimported == 1);
        REQUIRE(handle.state() == asset_state::LOADED);
        CHECK(handle.get<test_asset>()->content == "late");

        SUBCASE("once the slot has loaded, a new damage is repaired like the first") {
            fixture.controller.update();   // a frame passes with the slot loaded
            handle = asset_handle();
            REQUIRE(fixture.pipeline.manager->collect() == 1);
            damage_cached_payload(fixture.pipeline, late);
            handle = fixture.pipeline.manager->load(late);
            fixture.pipeline.manager->flush();
            REQUIRE(handle.state() == asset_state::FAILED);

            fixture.controller.update();
            fixture.pipeline.manager->flush();
            CHECK(fixture.controller.last_report().sourcesReimported == 1);
            REQUIRE(handle.state() == asset_state::LOADED);
            CHECK(handle.get<test_asset>()->content == "late");
        }
    }

    TEST_CASE("regression - A9-6 a damaged cached file whose source cannot be imported is repaired when it can") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        fixture.pipeline.write_source("late.ta", "late");
        fixture.pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id late = fixture.pipeline.id_of("late.ta");

        // The source breaks, so the cached file of its last good import stays in use, and that file is damaged.
        fixture.pipeline.write_source("late.ta", "fail\nlate");
        fixture.tick();
        REQUIRE(fixture.pipeline.database->status_of(late) == std::optional(asset_record_status::IMPORT_FAILED));
        damage_cached_payload(fixture.pipeline, late);
        asset_handle handle = fixture.pipeline.manager->load(late);
        fixture.pipeline.manager->flush();
        REQUIRE(handle.state() == asset_state::FAILED);
        CHECK(fixture.pipeline.manager->last_error(late)->is(assets_error::CACHE_CORRUPT));

        // An import would fail again, so none is tried, and that does not count as the one repair.
        fixture.controller.update();
        fixture.pipeline.manager->flush();
        CHECK(fixture.controller.last_report().sourcesReimported == 0);
        CHECK(handle.state() == asset_state::FAILED);

        // The source is put back as it was. Its import writes the payload it had before the damage, so no asset
        // counts as changed. The slot is asked again all the same, in the update that imported the source: that
        // import was its repair, and no second one follows.
        fixture.pipeline.write_source("late.ta", "late");
        fixture.tick();
        CHECK(fixture.controller.last_report().sourcesReimported == 1);
        REQUIRE(handle.state() == asset_state::LOADED);
        CHECK(handle.get<test_asset>()->content == "late");
        fixture.controller.update();
        CHECK(fixture.controller.last_report().sourcesReimported == 0);
    }

    TEST_CASE("regression - A9-6 a damaged cached file is repaired after an import that another caller ran") {
        using operation = probe_file_system::operation;
        pipeline_fixture pipeline(PROBED_DATABASE);
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        polling_file_watcher watcher(*pipeline.fileSystem, pipeline.jobs, 0.0);
        hot_reload_controller controller(*pipeline.database, *pipeline.manager, watcher, pipeline.jobs);
        pipeline.write_source("late.ta", "late");
        pipeline.scan_and_import();
        const asset_id late = pipeline.id_of("late.ta");
        watcher.add_root("assets");
        CONJURE_REQUIRE_OK(watcher.snapshot());
        const auto tick = [&watcher, &controller, &pipeline]() {
            CONJURE_REQUIRE_OK(watcher.scan_now());
            CONJURE_REQUIRE_OK(watcher.scan_now());
            controller.update();
            pipeline.manager->flush();
        };
        asset_handle handle = {};
        const auto load_damaged_file = [&pipeline, &handle, &late]() {
            damage_cached_payload(pipeline, late);
            handle = pipeline.manager->load(late);
            pipeline.manager->flush();
            REQUIRE(handle.state() == asset_state::FAILED);
            CHECK(pipeline.manager->last_error(late)->is(assets_error::CACHE_CORRUPT));
        };
        // The source is saved while the cache cannot take a file (a full disk): its import fails, and the cached
        // file of the import before it stays in use.
        const auto save_on_a_full_disk = [&pipeline, &tick, &late]() {
            pipeline.write_source("late.ta", "later");
            pipeline.probe.fail_call(operation::WRITE_FILE, ".cab.tmp", 1);
            tick();
            REQUIRE(pipeline.database->status_of(late) == std::optional(asset_record_status::IMPORT_FAILED));
        };

        SUBCASE("the cached file is damaged after the import failed") {
            save_on_a_full_disk();
            load_damaged_file();
            // An import that failed waits for a change, so none is tried, and no repair is spent.
            tick();
            CHECK(controller.last_report().sourcesReimported == 0);
        }
        SUBCASE("the cached file was damaged before, and the import that failed was to repair it") {
            load_damaged_file();
            save_on_a_full_disk();
        }
        REQUIRE(handle.state() == asset_state::FAILED);

        // The disk has room again, and the source is imported from the editor. No file changed, so the watcher
        // reports nothing, and the slot still holds the failure of the damaged file. Its repair is still owed.
        const std::vector<asset_id> asked = {late};
        CONJURE_REQUIRE_OK(pipeline.database->import(asked, pipeline.jobs));
        REQUIRE(pipeline.database->status_of(late) == std::optional(asset_record_status::OK));
        tick();
        CHECK(controller.last_report().changesSeen == 0);
        CHECK(controller.last_report().sourcesReimported == 1);
        REQUIRE(handle.state() == asset_state::LOADED);
        CHECK(handle.get<test_asset>()->content == "later");
    }

    TEST_CASE("regression - A9-6 a damaged cached file of a source that moved in the same update is repaired") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        fixture.pipeline.write_source("late.ta", "late");
        fixture.pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id late = fixture.pipeline.id_of("late.ta");
        damage_cached_payload(fixture.pipeline, late);
        asset_handle handle = fixture.pipeline.manager->load(late);
        fixture.pipeline.manager->flush();
        REQUIRE(handle.state() == asset_state::FAILED);

        // The source is moved with its meta before hot reload has seen the failed load. A source that was only
        // moved is not imported, so its slot reads the damaged file once more. That was not its repair.
        move_outside_editor(*fixture.pipeline.fileSystem, "assets/late.ta", "assets/moved/late.ta");
        fixture.tick();
        CHECK(fixture.controller.last_report().sourcesReimported == 0);
        REQUIRE(handle.state() == asset_state::FAILED);
        CHECK(fixture.pipeline.manager->last_error(late)->is(assets_error::CACHE_CORRUPT));

        fixture.tick();
        CHECK(fixture.controller.last_report().sourcesReimported == 1);
        REQUIRE(handle.state() == asset_state::LOADED);
        CHECK(handle.get<test_asset>()->content == "late");
    }

    TEST_CASE("regression - code sweep F314 a watcher that looked before the start-up scan imports nothing twice") {
        pipeline_fixture pipeline(0);
        polling_file_watcher watcher(*pipeline.fileSystem, pipeline.jobs, 0.0);
        hot_reload_controller controller(*pipeline.database, *pipeline.manager, watcher, pipeline.jobs);
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        pipeline.write_source("good.ta", "sub Part\ngood");   // its import adds a sub-asset's uuid to the meta
        pipeline.write_source("broken.ta", "fail\nbroken");   // its import fails
        pipeline.write_source("early.ta", "v1");
        pipeline.write_source("ring_a.ta", "dep-path ring_b.ta\na");   // the two depend on each other
        pipeline.write_source("ring_b.ta", "dep-path ring_a.ta\nb");
        CONJURE_REQUIRE_OK(pipeline.fileSystem->write_file("assets/notes.xyz", bytes_of("no importer takes this")));

        // The engine's order at start-up: the watcher looks first, then the scan writes a meta beside each of
        // the six files and the import runs.
        watcher.add_root("assets");
        CONJURE_REQUIRE_OK(watcher.snapshot());
        CONJURE_REQUIRE_OK(pipeline.database->scan());
        CONJURE_REQUIRE_OK(pipeline.database->import_stale(pipeline.jobs));
        const asset_id broken = pipeline.id_of("broken.ta");
        const asset_id notes = pipeline.id_of("notes.xyz");
        REQUIRE(pipeline.database->status_of(broken) == std::optional(asset_record_status::IMPORT_FAILED));
        REQUIRE(pipeline.database->status_of(notes) == std::optional(asset_record_status::NO_IMPORTER));
        const asset_id ring = pipeline.id_of("ring_a.ta");
        REQUIRE(pipeline.database->status_of(ring) == std::optional(asset_record_status::CYCLIC_DEPENDENCY));
        const u32 errors = logs.count(core::log_level::ERR);
        const u32 warnings = logs.count(core::log_level::WARN);

        // So the watcher's first report is those six metas, and not one of them asks for an import: the good
        // sources are up to date, the failed import has run for this source and this meta, the import of the
        // two in the ring is how their cycle was found, and nothing imports the last file.
        CONJURE_REQUIRE_OK(watcher.scan_now());
        CONJURE_REQUIRE_OK(watcher.scan_now());
        controller.update();
        CHECK(controller.last_report().changesSeen == 6);
        CHECK(controller.last_report().sourcesReimported == 0);
        CHECK(logs.count(core::log_level::ERR) == errors);
        CHECK(logs.count(core::log_level::WARN) == warnings);

        // A meta that someone changed afterwards is another matter. The import may have been refused for what
        // the meta said, so it runs again (and here fails again, with its line in the log).
        core::result<asset_meta> edited = read_asset_meta(*pipeline.fileSystem, "assets/broken.ta.meta");
        CONJURE_REQUIRE_OK(edited);
        edited.value().subAssets.push_back(sub_asset_entry{.subPath = "Extra", .id = test_id(90)});
        CONJURE_REQUIRE_OK(write_asset_meta(*pipeline.fileSystem, "assets/broken.ta.meta", edited.value()));
        CONJURE_REQUIRE_OK(watcher.scan_now());
        CONJURE_REQUIRE_OK(watcher.scan_now());
        controller.update();
        CHECK(controller.last_report().changesSeen == 1);
        CHECK(logs.count(core::log_level::ERR) + logs.count(core::log_level::WARN) > errors + warnings);
        CHECK(pipeline.database->status_of(broken) == std::optional(asset_record_status::IMPORT_FAILED));

        // What this order is for: a file saved after the import read it, and one added after the scan listed
        // the folder, are changes like any other.
        pipeline.write_source("early.ta", "v2, saved during start-up");
        pipeline.write_source("late.ta", "late");
        CONJURE_REQUIRE_OK(watcher.scan_now());
        CONJURE_REQUIRE_OK(watcher.scan_now());
        controller.update();
        CHECK(controller.last_report().sourcesReimported == 2);
        const asset_id early = pipeline.id_of("early.ta");
        CHECK(text_of(pipeline.cache().read(early).value().payload) == "v2, saved during start-up");
        CHECK(pipeline.database->find_by_path("assets://late.ta").has_value());
    }

    TEST_CASE("regression - code sweep F314 a meta naming an importer registered after the scan is imported") {
        pipeline_fixture pipeline(0);
        polling_file_watcher watcher(*pipeline.fileSystem, pipeline.jobs, 0.0);
        hot_reload_controller controller(*pipeline.database, *pipeline.manager, watcher, pipeline.jobs);
        conjure::testing::log_capture logs = {};
        logs.allow_errors();

        // A module's importer is not registered yet when the scan runs, so the file its meta gives to that
        // importer is recorded NO_IMPORTER. The watcher looked before the meta was written.
        CONJURE_REQUIRE_OK(pipeline.importers.unregister_importer(std::string(test_importer::ID)));
        pipeline.write_source("plugin.ta", "plugin");
        watcher.add_root("assets");
        CONJURE_REQUIRE_OK(watcher.snapshot());
        asset_meta meta = {};
        meta.id = test_id(77);
        meta.importerId = std::string(test_importer::ID);
        meta.importerVersion = 1;
        CONJURE_REQUIRE_OK(write_asset_meta(*pipeline.fileSystem, "assets/plugin.ta.meta", meta));
        CONJURE_REQUIRE_OK(pipeline.database->scan());
        REQUIRE(pipeline.database->status_of(test_id(77)) == std::optional(asset_record_status::NO_IMPORTER));

        SUBCASE("still not registered: the meta is no reason to try") {
            const u32 said = logs.count(core::log_level::ERR) + logs.count(core::log_level::WARN);
            CONJURE_REQUIRE_OK(watcher.scan_now());
            CONJURE_REQUIRE_OK(watcher.scan_now());
            controller.update();
            CHECK(controller.last_report().changesSeen == 1);
            CHECK(controller.last_report().sourcesReimported == 0);
            CHECK(logs.count(core::log_level::ERR) + logs.count(core::log_level::WARN) == said);
            CHECK(pipeline.database->status_of(test_id(77)) == std::optional(asset_record_status::NO_IMPORTER));
        }
        SUBCASE("registered by now: the meta's report imports the file") {
            CONJURE_REQUIRE_OK(pipeline.importers.register_importer(std::make_unique<test_importer>()));
            CONJURE_REQUIRE_OK(watcher.scan_now());
            CONJURE_REQUIRE_OK(watcher.scan_now());
            controller.update();
            CHECK(controller.last_report().sourcesReimported == 1);
            CHECK(pipeline.database->status_of(test_id(77)) == std::optional(asset_record_status::OK));
            CHECK(text_of(pipeline.cache().read(test_id(77)).value().payload) == "plugin");
        }
    }

    TEST_CASE("regression - hot reload imports nothing again that another caller wrote and imported") {
        reload_fixture fixture = {};
        pipeline_fixture &pipeline = fixture.pipeline;
        conjure::testing::log_capture logs = {};
        const auto import_now = [&pipeline](const asset_id &id) {
            const core::result<import_report> report = pipeline.database->import(
              std::span<const asset_id>(&id, 1),
              pipeline.jobs
            );
            CONJURE_REQUIRE_OK(report);
            REQUIRE(report.value().sourcesImported == 1);
        };

        SUBCASE("a file the editor copied in") {
            // The editor's import command: the file is written in one step, registered and imported. The watcher
            // reports the file and its meta a moment later.
            CONJURE_REQUIRE_OK(pipeline.fileSystem->write_file_atomic("assets/new.ta", bytes_of("new")));
            const core::result<asset_id> added = pipeline.database->add_file("assets://new.ta");
            CONJURE_REQUIRE_OK(added);
            import_now(added.value());
            CHECK(fixture.tick() == 0);
            CHECK(fixture.controller.last_report().changesSeen == 2);
            CHECK(fixture.controller.last_report().sourcesReimported == 0);
        }
        SUBCASE("a file the editor copied over an asset") {
            CONJURE_REQUIRE_OK(pipeline.fileSystem->write_file_atomic("assets/texture.ta", bytes_of("other pixels")));
            import_now(fixture.texture);
            CHECK(fixture.tick() == 0);
            CHECK(fixture.controller.last_report().changesSeen == 1);
            CHECK(fixture.controller.last_report().sourcesReimported == 0);

            // What is saved afterwards is imported as ever, also when the file keeps its size: its write time is
            // another.
            pipeline.write_source("texture.ta", "OTHER PIXELS");
            fixture.tick();
            CHECK(fixture.controller.last_report().sourcesReimported == 1);
            CHECK(text_of(pipeline.cache().read(fixture.texture).value().payload) == "OTHER PIXELS");
        }
        SUBCASE("a file the start-up scan found after the watcher's first look") {
            pipeline.write_source("between.ta", "between");
            pipeline.scan_and_import();
            CHECK(fixture.tick() == 0);
            CHECK(fixture.controller.last_report().changesSeen == 2);
            CHECK(fixture.controller.last_report().sourcesReimported == 0);
        }
    }

    TEST_CASE("hot_reload - an edit right after the editor's copy is imported, and what an undo puts back is right") {
        reload_fixture fixture = {};
        pipeline_fixture &pipeline = fixture.pipeline;
        core::vfs::file_system &files = *pipeline.fileSystem;
        conjure::testing::log_capture logs = {};
        const auto import_now = [&pipeline](const asset_id &id) {
            const core::result<import_report> report = pipeline.database->import(
              std::span<const asset_id>(&id, 1),
              pipeline.jobs
            );
            CONJURE_REQUIRE_OK(report);
            REQUIRE(report.value().sourcesImported == 1);
        };
        const auto cached = [&pipeline](const asset_id &id) {
            return text_of(pipeline.cache().read(id).value().payload);
        };

        SUBCASE("a file is copied in, and saved by another program before the watcher looks") {
            CONJURE_REQUIRE_OK(files.write_file_atomic("assets/new.ta", bytes_of("new")));
            const core::result<asset_id> added = pipeline.database->add_file("assets://new.ta");
            CONJURE_REQUIRE_OK(added);
            import_now(added.value());
            pipeline.write_source("new.ta", "NEW");   // the same size
            fixture.tick();
            CHECK(fixture.controller.last_report().sourcesReimported == 1);
            CHECK(cached(added.value()) == "NEW");
        }
        SUBCASE("a file is copied over an asset, and an undo writes the old bytes") {
            const std::string before = files.read_text_file("assets/texture.ta").value();
            CONJURE_REQUIRE_OK(files.write_file_atomic("assets/texture.ta", bytes_of("other")));
            import_now(fixture.texture);
            fixture.tick();
            CONJURE_REQUIRE_OK(files.write_file_atomic("assets/texture.ta", bytes_of(before)));
            import_now(fixture.texture);
            fixture.tick();
            CHECK(fixture.controller.last_report().sourcesReimported == 0);
            CHECK(cached(fixture.texture) == before);
        }
        SUBCASE("an asset is deleted, and an undo writes its file and its meta") {
            const std::string before = files.read_text_file("assets/texture.ta").value();
            const std::string meta = files.read_text_file("assets/texture.ta.meta").value();
            CONJURE_REQUIRE_OK(pipeline.database->delete_asset(fixture.texture));
            fixture.tick();
            CONJURE_REQUIRE_OK(files.write_file_atomic("assets/texture.ta.meta", bytes_of(meta)));
            CONJURE_REQUIRE_OK(files.write_file_atomic("assets/texture.ta", bytes_of(before)));
            const core::result<asset_id> added = pipeline.database->add_file("assets://texture.ta");
            CONJURE_REQUIRE_OK(added);
            CHECK(added.value() == fixture.texture);
            import_now(added.value());
            fixture.tick();
            CHECK(fixture.controller.last_report().sourcesReimported == 0);
            CHECK(cached(fixture.texture) == before);
            CHECK(pipeline.database->status_of(fixture.texture) == asset_record_status::OK);
        }
    }

    TEST_CASE("regression - a reported source with the size and write time of its record is imported when owed") {
        reload_fixture fixture = {};
        pipeline_fixture &pipeline = fixture.pipeline;
        core::vfs::file_system &files = *pipeline.fileSystem;
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        // What the editor's import command does, with or without its import.
        const auto copy_in = [&pipeline, &files](std::string_view name, std::string_view content, bool imported) {
            CONJURE_REQUIRE_OK(files.write_file_atomic("assets/" + std::string(name), bytes_of(content)));
            const core::result<asset_id> added = pipeline.database->add_file("assets://" + std::string(name));
            CONJURE_REQUIRE_OK(added);
            if (imported) {
                const core::result<import_report> report = pipeline.database->import(
                  std::span<const asset_id>(&added.value(), 1),
                  pipeline.jobs
                );
                CONJURE_REQUIRE_OK(report);
                REQUIRE(report.value().sourcesImported == 1);
            }
            return added.value();
        };

        SUBCASE("it was registered and never imported") {
            const asset_id added = copy_in("new.ta", "new", false);
            fixture.tick();
            CHECK(fixture.controller.last_report().sourcesReimported == 1);
            CHECK(text_of(pipeline.cache().read(added).value().payload) == "new");
        }
        SUBCASE("a scan took its edit up and nothing has imported it") {
            // The record has the size and write time of the edit already, and no meta is reported beside it.
            pipeline.write_source("texture.ta", "pixels v2");
            CONJURE_REQUIRE_OK(pipeline.database->scan());
            REQUIRE(pipeline.database->is_stale(fixture.texture));
            fixture.tick();
            CHECK(fixture.controller.last_report().sourcesReimported == 1);
            CHECK(text_of(pipeline.cache().read(fixture.texture).value().payload) == "pixels v2");
        }
        SUBCASE("its import failed, and the version the record knows is put back") {
            // The good version is kept aside (a move keeps a file's write time) and a broken one saved in its
            // place. Its import fails, so the record still has the size, time and hashes of the good version.
            CONJURE_REQUIRE_OK(files.create_directories("kept"));
            CONJURE_REQUIRE_OK(files.rename("assets/texture.ta", "kept/texture.ta"));
            pipeline.write_source("texture.ta", "fail\nbroken");
            fixture.tick();
            REQUIRE(pipeline.database->status_of(fixture.texture) == std::optional(asset_record_status::IMPORT_FAILED));

            CONJURE_REQUIRE_OK(files.rename("kept/texture.ta", "assets/texture.ta"));
            fixture.tick();
            CHECK(fixture.controller.last_report().sourcesReimported == 1);
            CHECK(pipeline.database->status_of(fixture.texture) == std::optional(asset_record_status::OK));
        }
        SUBCASE("it is read by another source as a side file") {
            pipeline.write_source("reader.ta", "side new.ta\nreader");
            fixture.tick();
            const asset_id reader = pipeline.id_of("reader.ta");
            REQUIRE(pipeline.database->status_of(reader) == std::optional(asset_record_status::IMPORT_FAILED));
            fixture.tick();   // the reader's own meta is reported, and asks for nothing

            static_cast<void>(copy_in("new.ta", "new", true));
            fixture.tick();
            CHECK(fixture.controller.last_report().sourcesReimported == 1);   // the reader, not the file
            CHECK(pipeline.database->status_of(reader) == std::optional(asset_record_status::OK));
        }
        SUBCASE("its cached file is damaged") {
            const asset_id added = copy_in("new.ta", "new", true);
            damage_cached_payload(pipeline, added);
            const asset_handle handle = pipeline.manager->load(added);
            pipeline.manager->flush();
            REQUIRE(handle.state() == asset_state::FAILED);
            fixture.tick();
            CHECK(fixture.controller.last_report().sourcesReimported == 1);
            CHECK(handle.state() == asset_state::LOADED);
        }
        SUBCASE("an older version is put back with its old write time") {
            // The record has to describe the bytes that were imported last. With the size and time of the scan
            // before it, the file that is put back would pass for them.
            CONJURE_REQUIRE_OK(files.create_directories("kept"));
            CONJURE_REQUIRE_OK(files.rename("assets/texture.ta", "kept/texture.ta"));
            pipeline.write_source("texture.ta", "pixels, edited");
            fixture.tick();
            REQUIRE(fixture.controller.last_report().sourcesReimported == 1);

            CONJURE_REQUIRE_OK(files.rename("kept/texture.ta", "assets/texture.ta"));
            fixture.tick();
            CHECK(fixture.controller.last_report().sourcesReimported == 1);
            CHECK(text_of(pipeline.cache().read(fixture.texture).value().payload) == "pixels v1");
        }
    }

    TEST_CASE("hot_reload - the meta written by an import does not trigger a second import") {
        reload_fixture fixture = {};
        fixture.pipeline.write_source("fresh.ta", "fresh");
        CHECK(fixture.tick() == 0);
        CHECK(fixture.controller.last_report().sourcesReimported == 1);

        // The watcher now reports fresh.ta.meta ADDED: the import it describes already ran.
        CHECK(fixture.tick() == 0);
        CHECK(fixture.controller.last_report().changesSeen == 1);
        CHECK(fixture.controller.last_report().sourcesReimported == 0);
        CHECK(fixture.tick() == 0);
        CHECK(fixture.controller.last_report().sourcesReimported == 0);
    }

    TEST_CASE("regression - a side file missing at import re-imports its owner when it appears") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        fixture.pipeline.write_source("model.ta", "side model.bin\nmodel");
        fixture.pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id model = fixture.pipeline.id_of("model.ta");
        CHECK(fixture.pipeline.database->find(model)->status == asset_record_status::IMPORT_FAILED);
        CHECK(fixture.pipeline.database->owners_of_side_file("assets://model.bin") == std::vector<asset_id>{model});

        CONJURE_REQUIRE_OK(fixture.pipeline.fileSystem->write_file("assets/model.bin", bytes_of("mesh")));
        fixture.tick();
        CHECK(fixture.controller.last_report().sourcesReimported >= 1);
        CHECK(fixture.pipeline.database->find(model)->status == asset_record_status::OK);
        REQUIRE(fixture.pipeline.cache().contains(model));
        CHECK(text_of(fixture.pipeline.cache().read(model).value().payload) == "model|mesh");
    }

    TEST_CASE("hot_reload - an added source is registered and importable") {
        reload_fixture fixture = {};
        fixture.pipeline.write_source("fresh.ta", "fresh");
        CHECK(fixture.tick() == 0);
        const std::optional<asset_id> fresh = fixture.pipeline.database->find_by_path("assets://fresh.ta");
        REQUIRE(fresh.has_value());
        CHECK(fixture.pipeline.cache().contains(*fresh));
        core::result<asset_handle> handle = fixture.pipeline.manager->load_blocking(*fresh);
        CONJURE_REQUIRE_OK(handle);
        CHECK(handle.value().get<test_asset>()->content == "fresh");
    }

    TEST_CASE(
      "regression - code sweep F301 one hot reload frame with several changed files writes the snapshot once"
    ) {
        using operation = probe_file_system::operation;
        pipeline_fixture pipeline(PROBED_DATABASE);
        polling_file_watcher watcher(*pipeline.fileSystem, pipeline.jobs, 0.0);
        hot_reload_controller controller(*pipeline.database, *pipeline.manager, watcher, pipeline.jobs);
        pipeline.write_source("gone.ta", "gone");
        pipeline.scan_and_import();
        const asset_id gone = pipeline.id_of("gone.ta");
        watcher.add_root("assets");
        CONJURE_REQUIRE_OK(watcher.snapshot());

        // What a branch switch or an art tool does between two frames: several files at once.
        pipeline.write_source("one.ta", "one");
        pipeline.write_source("two.ta", "two");
        pipeline.write_source("three.ta", "three");
        CONJURE_REQUIRE_OK(pipeline.fileSystem->remove("assets/gone.ta"));
        CONJURE_REQUIRE_OK(watcher.scan_now());
        CONJURE_REQUIRE_OK(watcher.scan_now());
        pipeline.probe.reset_counts();
        controller.update();
        REQUIRE(controller.last_report().changesSeen == 4);
        CHECK(controller.last_report().sourcesReimported == 3);
        CHECK(pipeline.probe.count(operation::WRITE_FILE_ATOMIC, "db.bin") == 1);

        // The one write came after the frame's last edit: a database opened from it knows all of them.
        asset_database reopened(*pipeline.fileSystem, pipeline.importers, pipeline.manager->types());
        CONJURE_REQUIRE_OK(reopened.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(reopened.add_mount("engine", "engine"));
        CONJURE_REQUIRE_OK(reopened.open(".conjure/cache", "test"));
        CHECK(reopened.status_of(gone) == std::optional<asset_record_status>(asset_record_status::MISSING_SOURCE));
        for (const std::string_view added : {"assets://one.ta", "assets://two.ta", "assets://three.ta"}) {
            CAPTURE(added);
            const std::optional<asset_id> id = reopened.find_by_path(added);
            REQUIRE(id.has_value());
            CHECK(reopened.status_of(*id) == std::optional<asset_record_status>(asset_record_status::OK));
            CHECK(reopened.type_of(*id).has_value());   // imported, not only registered
        }
        CHECK(reopened.stale_ids().empty());

        // The next frame sees only the metas that frame wrote. Nothing is edited, so nothing is written.
        CONJURE_REQUIRE_OK(watcher.scan_now());
        CONJURE_REQUIRE_OK(watcher.scan_now());
        pipeline.probe.reset_counts();
        controller.update();
        CHECK(controller.last_report().changesSeen == 3);
        CHECK(controller.last_report().sourcesReimported == 0);
        CHECK(pipeline.probe.count(operation::WRITE_FILE_ATOMIC, "db.bin") == 0);
    }

    TEST_CASE("regression - hot reload does not import the cache files of a mount whose root holds the cache") {
        using operation = probe_file_system::operation;
        // An assets folder outside the project: the watched root, the mount's root and the folder that holds
        // the cache are one. Every import writes a blob, the snapshot and the import log there.
        pipeline_fixture pipeline(0, asset_type_flags::NONE);   // lends its importers, types, jobs and manager
        core::vfs::memory_file_system outside = {};
        probe_file_system probe(outside);
        asset_database database(probe, pipeline.importers, pipeline.manager->types(), &pipeline.jobs);
        CONJURE_REQUIRE_OK(database.add_mount("assets", ""));
        CONJURE_REQUIRE_OK(database.open(".conjure/cache", "test"));
        CONJURE_REQUIRE_OK(outside.write_file("hero.ta", bytes_of("hero v1")));
        CONJURE_REQUIRE_OK(database.scan());
        CONJURE_REQUIRE_OK(database.import_stale(pipeline.jobs));
        // The project's second start: the cache files exist when the scan runs.
        CONJURE_REQUIRE_OK(database.scan());
        CONJURE_REQUIRE_OK(database.import_stale(pipeline.jobs));
        REQUIRE(database.find_by_path("assets://hero.ta").has_value());

        polling_file_watcher watcher(probe, pipeline.jobs, 0.0);
        hot_reload_controller controller(database, *pipeline.manager, watcher, pipeline.jobs);
        watcher.add_root("");
        CONJURE_REQUIRE_OK(watcher.snapshot());
        const auto frame = [&watcher, &controller]() {
            CONJURE_REQUIRE_OK(watcher.scan_now());
            CONJURE_REQUIRE_OK(watcher.scan_now());
            controller.update();
        };

        // The first save: one source is imported, which rewrites its blob, the snapshot and the log.
        CONJURE_REQUIRE_OK(outside.write_file("hero.ta", bytes_of("hero v2, longer")));
        frame();
        CHECK(controller.last_report().sourcesReimported == 1);
        CHECK(database.record_count() == 1);

        // Those writes are the next frame's changes. None of them is a source, so nothing is imported or
        // written again, in this frame or a later one.
        probe.reset_counts();
        for (u32 later = 0; later < 3; ++later) {
            CAPTURE(later);
            frame();
            CHECK(controller.last_report().sourcesReimported == 0);
            CHECK(database.record_count() == 1);
        }
        CHECK(probe.count(operation::WRITE_FILE_ATOMIC, "db.bin") == 0);
        CHECK(probe.count(operation::WRITE_FILE_ATOMIC, ".meta") == 0);
        CHECK(probe.count(operation::WRITE_FILE_ATOMIC, "import_log.txt") == 0);

        // A new source while the editor runs. Its import writes a cached file that was not there before, so
        // the watcher reports a file added inside the cache. The scan's rule cannot help here: only the
        // controller's own skip keeps it from asking the database to add that file, which the database refuses
        // with a warning for every new asset.
        conjure::testing::log_capture logs = {};
        CONJURE_REQUIRE_OK(outside.write_file("new.ta", bytes_of("new")));
        for (u32 later = 0; later < 3; ++later) {
            CAPTURE(later);
            frame();
        }
        CHECK(database.find_by_path("assets://new.ta").has_value());
        CHECK(database.record_count() == 2);
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE(
      "regression - code sweep F299 a source moved with its meta outside the editor keeps its uuid and stays "
      "loadable"
    ) {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        pipeline_fixture &pipeline = fixture.pipeline;
        pipeline.write_source("prop.ta", "prop");
        pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id prop = pipeline.id_of("prop.ta");
        const asset_handle handle = pipeline.manager->load(prop);
        pipeline.manager->flush();
        REQUIRE(handle.state() == asset_state::LOADED);
        const test_asset *loaded = handle.get<test_asset>();
        fixture.events.clear();

        move_outside_editor(*pipeline.fileSystem, "assets/prop.ta", "assets/moved/prop.ta");
        CHECK(fixture.tick() == 0);
        CHECK(fixture.controller.last_report().sourcesReimported == 0);
        CHECK(pipeline.database->find_by_path("assets://moved/prop.ta") == std::optional<asset_id>(prop));
        CHECK_FALSE(pipeline.database->find_by_path("assets://prop.ta").has_value());
        CHECK(pipeline.database->status_of(prop) == asset_record_status::OK);
        CHECK(handle.state() == asset_state::LOADED);
        CHECK(handle.get<test_asset>() == loaded);
        CHECK(fixture.events.empty());
        CHECK_FALSE(logs.contains(core::log_level::WARN, "cannot add"));
        CHECK(logs.count(core::log_level::WARN) == 0);

        // Nothing is left to do in the frames after, and a fresh load reads the asset at its new place.
        for (u32 frame = 0; frame < 2; ++frame) {
            CAPTURE(frame);
            CHECK(fixture.tick() == 0);
            CHECK(fixture.controller.last_report().sourcesReimported == 0);
            CHECK(fixture.events.empty());
        }
        core::result<asset_handle> again = pipeline.manager->load_blocking(prop);
        CONJURE_REQUIRE_OK(again);
        CHECK(again.value().get<test_asset>()->content == "prop");

        // Once more, to a name that sorts after the old one. The watcher reports the old name's removal first,
        // and the removal of the old meta still finds the record at the old path: that alone must not import it.
        move_outside_editor(*pipeline.fileSystem, "assets/moved/prop.ta", "assets/stored/prop.ta");
        CHECK(fixture.tick() == 0);
        CHECK(fixture.controller.last_report().sourcesReimported == 0);
        CHECK(pipeline.database->find_by_path("assets://stored/prop.ta") == std::optional<asset_id>(prop));
        CHECK_FALSE(pipeline.database->find_by_path("assets://moved/prop.ta").has_value());
        CHECK(pipeline.database->status_of(prop) == asset_record_status::OK);
        CHECK(handle.get<test_asset>() == loaded);
        CHECK(fixture.events.empty());
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("regression - code sweep F299 a moved source with sub-assets keeps every sub-asset") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        pipeline_fixture &pipeline = fixture.pipeline;
        asset_manager &manager = *pipeline.manager;
        pipeline.write_source("robot.ta", "sub Body\nsub Head\nrobot");
        pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id robot = pipeline.id_of("robot.ta");
        const asset_id body = pipeline.id_of("robot.ta#Body");
        const asset_id head = pipeline.id_of("robot.ta#Head");
        const usize records = pipeline.database->record_count();
        const asset_handle robotHandle = manager.load(robot);
        const asset_handle bodyHandle = manager.load(body);
        const asset_handle headHandle = manager.load(head);
        manager.flush();
        REQUIRE(robotHandle.state() == asset_state::LOADED);
        REQUIRE(bodyHandle.state() == asset_state::LOADED);
        REQUIRE(headHandle.state() == asset_state::LOADED);
        const test_asset *loadedBody = bodyHandle.get<test_asset>();
        const test_asset *loadedHead = headHandle.get<test_asset>();
        fixture.events.clear();

        move_outside_editor(*pipeline.fileSystem, "assets/robot.ta", "assets/parts/robot.ta");
        CHECK(fixture.tick() == 0);
        CHECK(pipeline.database->record_count() == records);
        CHECK(pipeline.database->find_by_path("assets://parts/robot.ta") == std::optional<asset_id>(robot));
        CHECK(pipeline.database->find_by_path("assets://parts/robot.ta#Body") == std::optional<asset_id>(body));
        CHECK(pipeline.database->find_by_path("assets://parts/robot.ta#Head") == std::optional<asset_id>(head));
        for (const asset_id &id : std::array{robot, body, head}) {
            CAPTURE(id);
            CHECK(pipeline.database->status_of(id) == asset_record_status::OK);
            CHECK(manager.state_of(id) == asset_state::LOADED);
        }
        CHECK(bodyHandle.get<test_asset>() == loadedBody);
        CHECK(headHandle.get<test_asset>() == loadedHead);
        CHECK(fixture.events.empty());
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("regression - code sweep F299 a load refused while the source was away succeeds after the move") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        pipeline_fixture &pipeline = fixture.pipeline;
        asset_manager &manager = *pipeline.manager;
        pipeline.write_source("prop.ta", "prop");
        pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id prop = pipeline.id_of("prop.ta");
        core::result<std::vector<std::byte>> meta = pipeline.fileSystem->read_file("assets/prop.ta.meta");
        CONJURE_REQUIRE_OK(meta);

        // The files leave in one frame and arrive in a later one (a slow mover, or a move across disks).
        CONJURE_REQUIRE_OK(pipeline.fileSystem->remove("assets/prop.ta"));
        CONJURE_REQUIRE_OK(pipeline.fileSystem->remove("assets/prop.ta.meta"));
        CHECK(fixture.tick() == 0);
        REQUIRE(pipeline.database->status_of(prop) == asset_record_status::MISSING_SOURCE);
        const asset_handle handle = manager.load(prop);
        manager.flush();
        REQUIRE(handle.state() == asset_state::FAILED);
        CHECK(CONJURE_REQUIRE_NOT_NULL(manager.last_error(prop)).is(assets_error::NOT_FOUND));

        CONJURE_REQUIRE_OK(pipeline.fileSystem->create_directories("assets/moved"));
        CONJURE_REQUIRE_OK(pipeline.fileSystem->write_file("assets/moved/prop.ta.meta", meta.value()));
        CONJURE_REQUIRE_OK(pipeline.fileSystem->write_file("assets/moved/prop.ta", bytes_of("prop")));
        CHECK(fixture.tick() == 1);
        CHECK(pipeline.database->find_by_path("assets://moved/prop.ta") == std::optional<asset_id>(prop));
        CHECK(pipeline.database->status_of(prop) == asset_record_status::OK);
        CHECK(handle.state() == asset_state::LOADED);
        CHECK(CONJURE_REQUIRE_NOT_NULL(handle.get<test_asset>()).content == "prop");
        CHECK_FALSE(logs.contains(core::log_level::WARN, "cannot add"));
    }

    TEST_CASE("regression - code sweep F299 a rename that only changes letter case is followed") {
        pipeline_fixture pipeline = {};
        conjure::testing::log_capture logs = {};
        scripted_file_watcher watcher = {};
        hot_reload_controller controller(*pipeline.database, *pipeline.manager, watcher, pipeline.jobs);
        pipeline.write_source("a.ta", "one");
        pipeline.scan_and_import();
        const asset_id id = pipeline.id_of("a.ta");

        // On a disk that ignores case both names answer after the rename, which two files stand in for here.
        // The watcher reports in path order, upper case first: the new name is seen before the old one goes.
        copy_outside_editor(*pipeline.fileSystem, "assets/a.ta", "assets/A.ta");
        watcher.queue(file_change_kind::ADDED, "assets/A.ta");
        watcher.queue(file_change_kind::ADDED, "assets/A.ta.meta");
        watcher.queue(file_change_kind::REMOVED, "assets/a.ta");
        watcher.queue(file_change_kind::REMOVED, "assets/a.ta.meta");
        controller.update();
        CHECK(pipeline.database->find_by_path("assets://A.ta") == std::optional<asset_id>(id));
        CHECK_FALSE(pipeline.database->find_by_path("assets://a.ta").has_value());
        CHECK(pipeline.database->status_of(id) == asset_record_status::OK);
        CHECK(controller.last_report().sourcesReimported == 0);
        CHECK(logs.count(core::log_level::WARN) == 0);

        controller.update();
        CHECK(controller.last_report().changesSeen == 0);
        CHECK(pipeline.database->status_of(id) == asset_record_status::OK);
    }

    TEST_CASE(
      "regression - code sweep F299 a copy refused for its uuid is taken up when the original is deleted later"
    ) {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        pipeline_fixture &pipeline = fixture.pipeline;
        pipeline.write_source("robot.ta", "sub Body\nrobot");
        pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id robot = pipeline.id_of("robot.ta");
        const asset_id body = pipeline.id_of("robot.ta#Body");
        const asset_handle handle = pipeline.manager->load(body);
        pipeline.manager->flush();
        REQUIRE(handle.state() == asset_state::LOADED);
        const test_asset *loaded = handle.get<test_asset>();
        fixture.events.clear();

        // Copy first: while the original is there the copy is a copy, and it is refused.
        copy_outside_editor(*pipeline.fileSystem, "assets/robot.ta", "assets/kept/robot.ta");
        CHECK(fixture.tick() == 0);
        CHECK(logs.contains(core::log_level::WARN, "hot reload cannot add 'assets://kept/robot.ta'"));
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK_FALSE(pipeline.database->find_by_path("assets://kept/robot.ta").has_value());
        CHECK(pipeline.database->find_by_path("assets://robot.ta") == std::optional<asset_id>(robot));

        // Then the original goes, in a later frame. The copy is asked one watcher pass after the removal was
        // reported, because a rename can report its old name one pass before its new one. Until then the
        // asset is missing.
        CONJURE_REQUIRE_OK(pipeline.fileSystem->remove("assets/robot.ta"));
        CONJURE_REQUIRE_OK(pipeline.fileSystem->remove("assets/robot.ta.meta"));
        CHECK(fixture.tick() == 0);
        CHECK(pipeline.database->status_of(robot) == asset_record_status::MISSING_SOURCE);
        CHECK_FALSE(pipeline.database->find_by_path("assets://kept/robot.ta").has_value());

        // The copy is the asset now.
        CHECK(fixture.tick() == 0);
        CHECK(fixture.controller.last_report().sourcesReimported == 0);
        CHECK(pipeline.database->find_by_path("assets://kept/robot.ta") == std::optional<asset_id>(robot));
        CHECK(pipeline.database->find_by_path("assets://kept/robot.ta#Body") == std::optional<asset_id>(body));
        CHECK_FALSE(pipeline.database->find_by_path("assets://robot.ta").has_value());
        CHECK(pipeline.database->status_of(robot) == asset_record_status::OK);
        CHECK(pipeline.database->status_of(body) == asset_record_status::OK);
        CHECK(handle.state() == asset_state::LOADED);
        CHECK(handle.get<test_asset>() == loaded);
        CHECK(fixture.events.empty());
        CHECK(logs.count(core::log_level::WARN) == 1);
    }

    TEST_CASE("hot_reload - a refused copy that disappears is forgotten") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        pipeline_fixture &pipeline = fixture.pipeline;
        pipeline.write_source("prop.ta", "prop");
        pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id prop = pipeline.id_of("prop.ta");

        copy_outside_editor(*pipeline.fileSystem, "assets/prop.ta", "assets/spare/prop.ta");
        CHECK(fixture.tick() == 0);
        CHECK(logs.count(core::log_level::WARN) == 1);
        CONJURE_REQUIRE_OK(pipeline.fileSystem->remove("assets/spare/prop.ta"));
        CONJURE_REQUIRE_OK(pipeline.fileSystem->remove("assets/spare/prop.ta.meta"));
        CHECK(fixture.tick() == 0);
        CHECK(pipeline.database->find_by_path("assets://prop.ta") == std::optional<asset_id>(prop));
        CHECK(pipeline.database->status_of(prop) == asset_record_status::OK);

        // The original goes later. Nothing is left to take its place, and nothing complains about the copy.
        CONJURE_REQUIRE_OK(pipeline.fileSystem->remove("assets/prop.ta"));
        CHECK(fixture.tick() == 0);
        CHECK(pipeline.database->find_by_path("assets://prop.ta") == std::optional<asset_id>(prop));
        CHECK(pipeline.database->status_of(prop) == asset_record_status::MISSING_SOURCE);
        CHECK_FALSE(pipeline.database->find_by_path("assets://spare/prop.ta").has_value());
        CHECK(logs.count(core::log_level::WARN) == 1);
    }

    TEST_CASE("hot_reload - a rename beats an older refused copy of the same uuid") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        pipeline_fixture &pipeline = fixture.pipeline;
        pipeline.write_source("a.ta", "one");
        pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id id = pipeline.id_of("a.ta");

        copy_outside_editor(*pipeline.fileSystem, "assets/a.ta", "assets/c.ta");
        CHECK(fixture.tick() == 0);
        CHECK_FALSE(pipeline.database->find_by_path("assets://c.ta").has_value());

        // a.ta is renamed to b.ta in one step. The rename reports a removal, which is a reason to ask a
        // refused copy again; the renamed file is the asset all the same, and the copy stays a copy, also in
        // the pass after, when it is asked.
        move_outside_editor(*pipeline.fileSystem, "assets/a.ta", "assets/b.ta");
        for (u32 pass = 0; pass < 2; ++pass) {
            CAPTURE(pass);
            CHECK(fixture.tick() == 0);
            CHECK(pipeline.database->find_by_path("assets://b.ta") == std::optional<asset_id>(id));
            CHECK_FALSE(pipeline.database->find_by_path("assets://c.ta").has_value());
            CHECK(pipeline.database->status_of(id) == asset_record_status::OK);
        }

        // The copy is still remembered: when b.ta goes as well, it takes the uuid one pass later.
        CONJURE_REQUIRE_OK(pipeline.fileSystem->remove("assets/b.ta"));
        CONJURE_REQUIRE_OK(pipeline.fileSystem->remove("assets/b.ta.meta"));
        CHECK(fixture.tick() == 0);
        CHECK_FALSE(pipeline.database->find_by_path("assets://c.ta").has_value());
        CHECK(fixture.tick() == 0);
        CHECK(pipeline.database->find_by_path("assets://c.ta") == std::optional<asset_id>(id));
        CHECK(pipeline.database->status_of(id) == asset_record_status::OK);
    }

    TEST_CASE("hot_reload - a refused copy waits for the next start after the editor deletes the original") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        pipeline_fixture &pipeline = fixture.pipeline;
        pipeline.write_source("prop.ta", "prop");
        pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id prop = pipeline.id_of("prop.ta");

        copy_outside_editor(*pipeline.fileSystem, "assets/prop.ta", "assets/kept/prop.ta");
        CHECK(fixture.tick() == 0);
        CHECK(logs.count(core::log_level::WARN) == 1);

        // The editor's delete erases the record at once, so the watcher's removal finds no owner, and the uuid
        // has no record. The copy is not given it: the editor can undo its delete, and the asset that comes back
        // needs its uuid free (the case below). The copy stays without a record, however long the session lasts.
        CONJURE_REQUIRE_OK(pipeline.database->delete_asset(prop));
        CHECK_FALSE(pipeline.database->find(prop).has_value());
        for (u32 pass = 0; pass < 3; ++pass) {
            CAPTURE(pass);
            CHECK(fixture.tick() == 0);
            CHECK_FALSE(pipeline.database->find(prop).has_value());
            CHECK_FALSE(pipeline.database->find_by_path("assets://kept/prop.ta").has_value());
            CHECK(fixture.controller.last_report().sourcesReimported == 0);
        }
        CHECK(logs.count(core::log_level::WARN) == 1);

        // The next start finds one file that declares the uuid, and that file is the asset.
        pipeline.scan_and_import();
        CHECK(pipeline.database->find_by_path("assets://kept/prop.ta") == std::optional<asset_id>(prop));
        CHECK(pipeline.database->status_of(prop) == asset_record_status::OK);
        core::result<asset_handle> loaded = pipeline.manager->load_blocking(prop);
        CONJURE_REQUIRE_OK(loaded);
        CHECK(loaded.value().get<test_asset>()->content == "prop");
    }

    TEST_CASE("regression - code sweep F299 the editor's delete can be undone while a refused copy is there") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        pipeline_fixture &pipeline = fixture.pipeline;
        pipeline.write_source("prop.ta", "prop");
        pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id prop = pipeline.id_of("prop.ta");
        core::result<std::vector<std::byte>> meta = pipeline.fileSystem->read_file("assets/prop.ta.meta");
        CONJURE_REQUIRE_OK(meta);

        // A backup copy made in a file manager, which is refused. Then the asset is deleted in the editor, and
        // the watcher has reported the files gone and asked the copy again before the user presses undo.
        copy_outside_editor(*pipeline.fileSystem, "assets/prop.ta", "assets/backup/prop.ta");
        CHECK(fixture.tick() == 0);
        CONJURE_REQUIRE_OK(pipeline.database->delete_asset(prop));
        CHECK(fixture.tick() == 0);
        CHECK(fixture.tick() == 0);

        // Undo writes both files back and registers the source again, which has to give the asset its uuid.
        CONJURE_REQUIRE_OK(pipeline.fileSystem->write_file("assets/prop.ta.meta", meta.value()));
        CONJURE_REQUIRE_OK(pipeline.fileSystem->write_file("assets/prop.ta", bytes_of("prop")));
        core::result<asset_id> restored = pipeline.database->add_file("assets://prop.ta");
        CONJURE_REQUIRE_OK(restored);
        CHECK(restored.value() == prop);
        fixture.tick();
        CHECK(pipeline.database->find_by_path("assets://prop.ta") == std::optional<asset_id>(prop));
        CHECK(pipeline.database->status_of(prop) == asset_record_status::OK);
        CHECK_FALSE(pipeline.database->find_by_path("assets://backup/prop.ta").has_value());
        CHECK(logs.count(core::log_level::WARN) == 1);   // the copy's refusal, and nothing since
    }

    TEST_CASE("hot_reload - of two refused copies the first takes the uuid and the other waits") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        pipeline_fixture &pipeline = fixture.pipeline;
        pipeline.write_source("prop.ta", "prop");
        pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id prop = pipeline.id_of("prop.ta");

        copy_outside_editor(*pipeline.fileSystem, "assets/prop.ta", "assets/first/prop.ta");
        copy_outside_editor(*pipeline.fileSystem, "assets/prop.ta", "assets/second/prop.ta");
        CHECK(fixture.tick() == 0);
        CHECK(logs.count(core::log_level::WARN) == 2);

        // (The copies are asked one watcher pass after the removal was reported.)
        CONJURE_REQUIRE_OK(pipeline.fileSystem->remove("assets/prop.ta"));
        CONJURE_REQUIRE_OK(pipeline.fileSystem->remove("assets/prop.ta.meta"));
        CHECK(fixture.tick() == 0);
        CHECK(fixture.tick() == 0);
        CHECK(pipeline.database->find_by_path("assets://first/prop.ta") == std::optional<asset_id>(prop));
        CHECK_FALSE(pipeline.database->find_by_path("assets://second/prop.ta").has_value());
        CHECK(pipeline.database->status_of(prop) == asset_record_status::OK);
        // The second copy was refused once, and is not complained about again when it is refused again.
        CHECK(logs.count(core::log_level::WARN) == 2);

        CONJURE_REQUIRE_OK(pipeline.fileSystem->remove("assets/first/prop.ta"));
        CONJURE_REQUIRE_OK(pipeline.fileSystem->remove("assets/first/prop.ta.meta"));
        CHECK(fixture.tick() == 0);
        CHECK(fixture.tick() == 0);
        CHECK(pipeline.database->find_by_path("assets://second/prop.ta") == std::optional<asset_id>(prop));
        CHECK(pipeline.database->status_of(prop) == asset_record_status::OK);
        CHECK(logs.count(core::log_level::WARN) == 2);
    }

    TEST_CASE("hot_reload - a refused copy that cannot be read when it is asked again is reported") {
        using operation = probe_file_system::operation;
        pipeline_fixture pipeline(PROBED_DATABASE);
        conjure::testing::log_capture logs = {};
        polling_file_watcher watcher(*pipeline.fileSystem, pipeline.jobs, 0.0);
        hot_reload_controller controller(*pipeline.database, *pipeline.manager, watcher, pipeline.jobs);
        pipeline.write_source("prop.ta", "prop");
        pipeline.scan_and_import();
        const asset_id prop = pipeline.id_of("prop.ta");
        watcher.add_root("assets");
        CONJURE_REQUIRE_OK(watcher.snapshot());
        const auto tick = [&watcher, &controller]() {
            CONJURE_REQUIRE_OK(watcher.scan_now());
            CONJURE_REQUIRE_OK(watcher.scan_now());
            controller.update();
        };

        copy_outside_editor(*pipeline.fileSystem, "assets/prop.ta", "assets/kept/prop.ta");
        tick();
        CHECK(logs.count(core::log_level::WARN) == 1);

        // The original goes while another program still holds the copy: its meta reads (read_text_file, which
        // the rule does not cover), its bytes do not. The copy has no record then, and the log has to say so.
        // (The copy is asked one watcher pass after the removal was reported.)
        CONJURE_REQUIRE_OK(pipeline.fileSystem->remove("assets/prop.ta"));
        CONJURE_REQUIRE_OK(pipeline.fileSystem->remove("assets/prop.ta.meta"));
        pipeline.probe.fail_call(operation::READ_FILE, "kept/prop.ta", 1);
        tick();
        CHECK(logs.count(core::log_level::WARN) == 1);
        tick();
        CHECK(logs.contains(core::log_level::WARN, "hot reload cannot add 'assets://kept/prop.ta'"));
        CHECK(logs.contains(core::log_level::WARN, "cannot read the moved source"));
        CHECK(logs.count(core::log_level::WARN) == 2);
        CHECK_FALSE(pipeline.database->find_by_path("assets://kept/prop.ta").has_value());
        CHECK(pipeline.database->find_by_path("assets://prop.ta") == std::optional<asset_id>(prop));
        CHECK(pipeline.database->status_of(prop) == asset_record_status::MISSING_SOURCE);
    }

    TEST_CASE("regression - code sweep F299 an asset that comes back to its path takes its uuid back from a copy") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        pipeline_fixture &pipeline = fixture.pipeline;
        pipeline.write_source("prop.ta", "prop");
        pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id prop = pipeline.id_of("prop.ta");
        core::result<std::vector<std::byte>> meta = pipeline.fileSystem->read_file("assets/prop.ta.meta");
        CONJURE_REQUIRE_OK(meta);
        const asset_handle handle = pipeline.manager->load(prop);
        pipeline.manager->flush();
        REQUIRE(handle.state() == asset_state::LOADED);

        // A copy is made in a file manager and refused. Then another branch is checked out, which has no
        // prop.ta. The copy is not in version control, so it stays, and it is the asset on that branch.
        copy_outside_editor(*pipeline.fileSystem, "assets/prop.ta", "assets/kept/prop.ta");
        CHECK(fixture.tick() == 0);
        CONJURE_REQUIRE_OK(pipeline.fileSystem->remove("assets/prop.ta"));
        CONJURE_REQUIRE_OK(pipeline.fileSystem->remove("assets/prop.ta.meta"));
        fixture.tick();
        fixture.tick();
        REQUIRE(pipeline.database->find_by_path("assets://kept/prop.ta") == std::optional<asset_id>(prop));
        pipeline.write_source("kept/prop.ta", "the copy, edited");
        fixture.tick();
        REQUIRE(CONJURE_REQUIRE_NOT_NULL(handle.get<test_asset>()).content == "the copy, edited");

        // Back on the first branch. The file at the path the asset had is the asset again, and what refers to
        // it shows that file's content, not the copy's.
        CONJURE_REQUIRE_OK(pipeline.fileSystem->write_file("assets/prop.ta.meta", meta.value()));
        CONJURE_REQUIRE_OK(pipeline.fileSystem->write_file("assets/prop.ta", bytes_of("prop")));
        fixture.tick();
        CHECK(pipeline.database->find_by_path("assets://prop.ta") == std::optional<asset_id>(prop));
        CHECK_FALSE(pipeline.database->find_by_path("assets://kept/prop.ta").has_value());
        CHECK(pipeline.database->status_of(prop) == asset_record_status::OK);
        CHECK(handle.state() == asset_state::LOADED);
        CHECK(CONJURE_REQUIRE_NOT_NULL(handle.get<test_asset>()).content == "prop");
        // The copy's first refusal, and the line that says which of the two files the project uses now.
        CHECK(logs.count(core::log_level::WARN) == 2);
        CHECK(logs.contains(
          core::log_level::WARN,
          "assets://prop.ta is back and is asset " + prop.to_string() +
            " again, so the project uses it and leaves out assets://kept/prop.ta"
        ));

        // The copy is a refused copy again: it is offered the uuid the next time the asset goes.
        fixture.tick();
        CHECK(pipeline.database->find_by_path("assets://prop.ta") == std::optional<asset_id>(prop));
        CONJURE_REQUIRE_OK(pipeline.fileSystem->remove("assets/prop.ta"));
        CONJURE_REQUIRE_OK(pipeline.fileSystem->remove("assets/prop.ta.meta"));
        fixture.tick();
        fixture.tick();
        CHECK(pipeline.database->find_by_path("assets://kept/prop.ta") == std::optional<asset_id>(prop));
        CHECK(pipeline.database->status_of(prop) == asset_record_status::OK);
    }

    TEST_CASE("regression - an asset that arrives in one update with a leftover copy of it keeps its uuid") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        pipeline_fixture &pipeline = fixture.pipeline;
        core::vfs::file_system &files = *pipeline.fileSystem;
        // (The watcher reports "robot - Copy.ta" before "robot.ta".)
        pipeline.write_source("props/robot.ta", "robot");
        pipeline.scan_and_import();
        const asset_id robot = pipeline.id_of("props/robot.ta");
        copy_outside_editor(files, "assets/props/robot.ta", "assets/props/robot - Copy.ta");
        std::string at = "assets://moved/robot.ta";
        std::string copyAt = "assets://moved/robot - Copy.ta";

        SUBCASE("their folder is renamed") {
            CONJURE_REQUIRE_OK(pipeline.database->scan());
            CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
            CONJURE_REQUIRE_OK(files.rename("assets/props", "assets/moved"));
            fixture.tick();
        }
        SUBCASE("their folder is copied and the old one is deleted later") {
            CONJURE_REQUIRE_OK(pipeline.database->scan());
            CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
            copy_outside_editor(files, "assets/props/robot.ta", "assets/moved/robot.ta");
            copy_outside_editor(files, "assets/props/robot - Copy.ta", "assets/moved/robot - Copy.ta");
            fixture.tick();
            CONJURE_REQUIRE_OK(files.remove_all("assets/props"));
            fixture.tick();
        }
        SUBCASE("they are copied one after the other, the leftover copy first, and the old folder is deleted") {
            CONJURE_REQUIRE_OK(pipeline.database->scan());
            CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
            copy_outside_editor(files, "assets/props/robot - Copy.ta", "assets/moved/robot - Copy.ta");
            fixture.tick();
            copy_outside_editor(files, "assets/props/robot.ta", "assets/moved/robot.ta");
            fixture.tick();
            CONJURE_REQUIRE_OK(files.remove_all("assets/props"));
            fixture.tick();
        }
        SUBCASE("both were away and come back") {
            at = "assets://props/robot.ta";
            copyAt = "assets://props/robot - Copy.ta";
            CONJURE_REQUIRE_OK(pipeline.database->scan());
            CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
            CONJURE_REQUIRE_OK(files.rename("assets/props", "kept"));
            fixture.tick();
            fixture.tick();
            REQUIRE(pipeline.database->status_of(robot) == asset_record_status::MISSING_SOURCE);
            CONJURE_REQUIRE_OK(files.rename("kept", "assets/props"));
            fixture.tick();
        }
        SUBCASE("both were away at a start and come back") {
            at = "assets://props/robot.ta";
            copyAt = "assets://props/robot - Copy.ta";
            CONJURE_REQUIRE_OK(files.rename("assets/props", "kept"));
            CONJURE_REQUIRE_OK(pipeline.database->scan());
            CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
            CONJURE_REQUIRE_OK(files.rename("kept", "assets/props"));
            fixture.tick();
        }
        fixture.tick();
        fixture.tick();
        CHECK(pipeline.database->find_by_path(at) == std::optional<asset_id>(robot));
        CHECK(pipeline.database->status_of(robot) == asset_record_status::OK);
        CHECK(pipeline.database->find_by_path(copyAt) != std::optional<asset_id>(robot));
    }

    TEST_CASE("regression - an asset takes its uuid back from a copy that was renamed or replaced since") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        pipeline_fixture &pipeline = fixture.pipeline;
        core::vfs::file_system &files = *pipeline.fileSystem;
        pipeline.write_source("prop.ta", "prop");
        pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id prop = pipeline.id_of("prop.ta");
        const auto settle = [&fixture] {
            for (u32 update = 0; update < 3; ++update) {
                fixture.tick();
            }
        };
        copy_outside_editor(files, "assets/prop.ta", "assets/kept/prop.ta");
        copy_outside_editor(files, "assets/prop.ta", "assets/older/prop.ta");
        settle();
        move_outside_editor(files, "assets/prop.ta", "away/prop.ta");
        settle();
        REQUIRE(pipeline.database->find_by_path("assets://kept/prop.ta") == std::optional<asset_id>(prop));

        SUBCASE("the copy was renamed") {
            move_outside_editor(files, "assets/kept/prop.ta", "assets/kept/renamed.ta");
            settle();
            REQUIRE(pipeline.database->find_by_path("assets://kept/renamed.ta") == std::optional<asset_id>(prop));
        }
        SUBCASE("the copy went and a second one took the uuid") {
            move_outside_editor(files, "assets/kept/prop.ta", "away/kept.ta");
            settle();
            REQUIRE(pipeline.database->find_by_path("assets://older/prop.ta") == std::optional<asset_id>(prop));
        }
        SUBCASE("the copy went, a second one took the uuid, and the first came back before the asset") {
            move_outside_editor(files, "assets/kept/prop.ta", "away/kept.ta");
            settle();
            move_outside_editor(files, "away/kept.ta", "assets/kept/prop.ta");
            settle();
            REQUIRE(pipeline.database->find_by_path("assets://kept/prop.ta") == std::optional<asset_id>(prop));
        }
        move_outside_editor(files, "away/prop.ta", "assets/prop.ta");
        settle();
        CHECK(pipeline.database->find_by_path("assets://prop.ta") == std::optional<asset_id>(prop));
        CHECK(pipeline.database->status_of(prop) == asset_record_status::OK);

        // The asset is where it belongs: a copy that goes and comes back takes nothing from it.
        const std::string copy = files.exists("assets/kept/prop.ta") ? "assets/kept/prop.ta" : "assets/older/prop.ta";
        move_outside_editor(files, copy, "away/copy.ta");
        settle();
        move_outside_editor(files, "away/copy.ta", copy);
        settle();
        CHECK(pipeline.database->find_by_path("assets://prop.ta") == std::optional<asset_id>(prop));
    }

    TEST_CASE("regression - an asset that comes back while the editor is closed takes its uuid back from a copy") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        pipeline_fixture &pipeline = fixture.pipeline;
        core::vfs::file_system &files = *pipeline.fileSystem;
        pipeline.write_source("prop.ta", "sub Part\nprop");
        pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id prop = pipeline.id_of("prop.ta");
        const std::optional<asset_id> part = pipeline.database->find_by_path("assets://prop.ta#Part");
        REQUIRE(part.has_value());

        // A copy beside the asset, and then a branch without the asset: the copy has the uuid there.
        copy_outside_editor(files, "assets/prop.ta", "assets/kept/prop.ta");
        fixture.tick();
        CONJURE_REQUIRE_OK(files.create_directories("away"));
        move_outside_editor(files, "assets/prop.ta", "away/prop.ta");
        fixture.tick();
        fixture.tick();
        REQUIRE(pipeline.database->find_by_path("assets://kept/prop.ta") == std::optional<asset_id>(prop));
        pipeline.write_source("kept/prop.ta", "sub Part\nthe copy, edited");
        fixture.tick();
        std::string copyAt = "assets://kept/prop.ta";

        // Every start is a new database over the same files.
        const auto start = [&pipeline](asset_database &database) {
            CONJURE_REQUIRE_OK(database.add_mount("assets", "assets"));
            CONJURE_REQUIRE_OK(database.add_mount("engine", "engine"));
            CONJURE_REQUIRE_OK(database.open(".conjure/cache", "test"));
            CONJURE_REQUIRE_OK(database.scan());
            CONJURE_REQUIRE_OK(database.import_stale(pipeline.jobs));
        };
        SUBCASE("the editor is closed on the other branch") {}
        SUBCASE("the editor is closed on the other branch and started there once more") {
            asset_database between(files, pipeline.importers, pipeline.manager->types(), &pipeline.jobs);
            start(between);
            REQUIRE(between.find_by_path(copyAt) == std::optional<asset_id>(prop));
        }
        SUBCASE("the copy is renamed while the editor is closed") {
            move_outside_editor(files, "assets/kept/prop.ta", "assets/kept/renamed.ta");
            copyAt = "assets://kept/renamed.ta";
        }
        SUBCASE("the copy is deleted while the editor is closed") {
            CONJURE_REQUIRE_OK(files.remove_all("assets/kept"));
            copyAt.clear();
        }
        move_outside_editor(files, "away/prop.ta", "assets/prop.ta");

        const usize warnings = logs.count(core::log_level::WARN);
        asset_database reopened(files, pipeline.importers, pipeline.manager->types(), &pipeline.jobs);
        start(reopened);
        CHECK(reopened.find_by_path("assets://prop.ta") == std::optional<asset_id>(prop));
        CHECK(reopened.find_by_path("assets://prop.ta#Part") == part);
        CHECK(reopened.status_of(prop) == asset_record_status::OK);
        CHECK(reopened.stale_ids().empty());
        const core::result<cooked_blob> cached = reopened.cache()->read(prop);
        CONJURE_REQUIRE_OK(cached);
        CHECK(text_of(cached.value().payload) == "prop");
        CHECK(logs.count(core::log_level::ERR) == 0);
        if (!copyAt.empty()) {
            const std::optional<asset_id> copy = reopened.find_by_path(copyAt);
            REQUIRE(copy.has_value());
            CHECK(reopened.status_of(*copy) == asset_record_status::DUPLICATE_UUID);
            CHECK(logs.count(core::log_level::WARN) == warnings + 2);
            CHECK(logs.contains(core::log_level::WARN, "so the project uses it and leaves out " + copyAt));
            CHECK(logs.contains(core::log_level::WARN, "already owned by assets://prop.ta; excluded"));
        }

        // Nothing is left to give back, and the start after that has nothing to do.
        CHECK_FALSE(reopened.was_uuid_taken_from(prop, "assets://prop.ta"));
        asset_database again(files, pipeline.importers, pipeline.manager->types(), &pipeline.jobs);
        CONJURE_REQUIRE_OK(again.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(again.add_mount("engine", "engine"));
        CONJURE_REQUIRE_OK(again.open(".conjure/cache", "test"));
        CHECK_FALSE(again.was_uuid_taken_from(prop, "assets://prop.ta"));
        core::result<scan_report> report = again.scan();
        CONJURE_REQUIRE_OK(report);
        CHECK(report.value().stale.empty());
        CHECK(again.find_by_path("assets://prop.ta") == std::optional<asset_id>(prop));
    }

    TEST_CASE("regression - an asset that comes back after a restart takes its uuid back in the open editor too") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        pipeline_fixture &pipeline = fixture.pipeline;
        core::vfs::file_system &files = *pipeline.fileSystem;
        pipeline.write_source("prop.ta", "prop");
        pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id prop = pipeline.id_of("prop.ta");
        copy_outside_editor(files, "assets/prop.ta", "assets/kept/prop.ta");
        fixture.tick();
        CONJURE_REQUIRE_OK(files.create_directories("away"));
        move_outside_editor(files, "assets/prop.ta", "away/prop.ta");
        fixture.tick();
        fixture.tick();
        REQUIRE(pipeline.database->find_by_path("assets://kept/prop.ta") == std::optional<asset_id>(prop));

        asset_database reopened(files, pipeline.importers, pipeline.manager->types(), &pipeline.jobs);
        CONJURE_REQUIRE_OK(reopened.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(reopened.add_mount("engine", "engine"));
        CONJURE_REQUIRE_OK(reopened.open(".conjure/cache", "test"));
        CONJURE_REQUIRE_OK(reopened.scan());
        polling_file_watcher watcher(files, pipeline.jobs, 0.0);
        watcher.add_root("assets");
        CONJURE_REQUIRE_OK(watcher.snapshot());
        hot_reload_controller controller(reopened, *pipeline.manager, watcher, pipeline.jobs);
        REQUIRE(reopened.find_by_path("assets://kept/prop.ta") == std::optional<asset_id>(prop));

        move_outside_editor(files, "away/prop.ta", "assets/prop.ta");
        for (u32 update = 0; update < 3; ++update) {
            CONJURE_REQUIRE_OK(watcher.scan_now());
            CONJURE_REQUIRE_OK(watcher.scan_now());
            controller.update();
        }
        CHECK(reopened.find_by_path("assets://prop.ta") == std::optional<asset_id>(prop));
        CHECK(reopened.status_of(prop) == asset_record_status::OK);
        CHECK_FALSE(reopened.find_by_path("assets://kept/prop.ta").has_value());
        CHECK_FALSE(reopened.was_uuid_taken_from(prop, "assets://prop.ta"));
    }

    TEST_CASE("hot_reload - a copy keeps the uuid at a start when another asset is at the original's path") {
        reload_fixture fixture = {};
        pipeline_fixture &pipeline = fixture.pipeline;
        core::vfs::file_system &files = *pipeline.fileSystem;
        pipeline.write_source("prop.ta", "prop");
        pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id prop = pipeline.id_of("prop.ta");
        copy_outside_editor(files, "assets/prop.ta", "assets/kept/prop.ta");
        fixture.tick();
        CONJURE_REQUIRE_OK(files.remove("assets/prop.ta"));
        CONJURE_REQUIRE_OK(files.remove("assets/prop.ta.meta"));
        fixture.tick();
        fixture.tick();
        REQUIRE(pipeline.database->was_uuid_taken_from(prop, "assets://prop.ta"));

        asset_meta other = {};
        other.id = asset_id::generate();
        SUBCASE("a file with its own .meta") {
            CONJURE_REQUIRE_OK(write_asset_meta(files, "assets/prop.ta.meta", other));
        }
        SUBCASE("a file without a .meta") {}
        pipeline.write_source("prop.ta", "another");
        asset_database reopened(files, pipeline.importers, pipeline.manager->types(), &pipeline.jobs);
        CONJURE_REQUIRE_OK(reopened.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(reopened.add_mount("engine", "engine"));
        CONJURE_REQUIRE_OK(reopened.open(".conjure/cache", "test"));
        CONJURE_REQUIRE_OK(reopened.scan());
        CHECK(reopened.find_by_path("assets://kept/prop.ta") == std::optional<asset_id>(prop));
        CHECK(reopened.status_of(prop) == asset_record_status::OK);
        const std::optional<asset_id> arrived = reopened.find_by_path("assets://prop.ta");
        REQUIRE(arrived.has_value());
        CHECK(*arrived != prop);
        CHECK(reopened.status_of(*arrived) != asset_record_status::DUPLICATE_UUID);
        CHECK(reopened.was_uuid_taken_from(prop, "assets://prop.ta"));   // the asset can still come back
    }

    TEST_CASE("regression - an asset that is back and was renamed since does not lose its uuid to its old path") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        pipeline_fixture &pipeline = fixture.pipeline;
        core::vfs::file_system &files = *pipeline.fileSystem;
        pipeline.write_source("chars/robot.ta", "robot");
        pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id robot = pipeline.id_of("chars/robot.ta");
        const auto settle = [&fixture] {
            for (u32 update = 0; update < 3; ++update) {
                fixture.tick();
            }
        };
        // A copy has the uuid on a branch without the asset, and is deleted there.
        copy_outside_editor(files, "assets/chars/robot.ta", "assets/backup/robot.ta");
        settle();
        CONJURE_REQUIRE_OK(files.rename("assets/chars", "kept"));
        settle();
        REQUIRE(pipeline.database->find_by_path("assets://backup/robot.ta") == std::optional<asset_id>(robot));
        CONJURE_REQUIRE_OK(files.remove_all("assets/backup"));
        settle();

        // The asset is back at its path, and its folder is renamed. Then the old version is put at the old path.
        CONJURE_REQUIRE_OK(files.rename("kept", "assets/chars"));
        settle();
        REQUIRE(pipeline.database->find_by_path("assets://chars/robot.ta") == std::optional<asset_id>(robot));
        CONJURE_REQUIRE_OK(files.rename("assets/chars", "assets/characters"));
        settle();
        REQUIRE(pipeline.database->find_by_path("assets://characters/robot.ta") == std::optional<asset_id>(robot));
        copy_outside_editor(files, "assets/characters/robot.ta", "assets/chars/robot.ta");
        settle();
        CHECK(pipeline.database->find_by_path("assets://characters/robot.ta") == std::optional<asset_id>(robot));
        CHECK(pipeline.database->status_of(robot) == asset_record_status::OK);
        CHECK_FALSE(pipeline.database->find_by_path("assets://chars/robot.ta").has_value());
    }

    TEST_CASE("regression - an asset that a copy has replaced is not said to be the file to delete") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        pipeline_fixture &pipeline = fixture.pipeline;
        core::vfs::file_system &files = *pipeline.fileSystem;
        pipeline.write_source("chars/robot.ta", "robot");
        pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id robot = pipeline.id_of("chars/robot.ta");
        const auto settle = [&fixture] {
            for (u32 update = 0; update < 3; ++update) {
                fixture.tick();
            }
        };
        copy_outside_editor(files, "assets/chars/robot.ta", "assets/backup/robot.ta");
        settle();
        CONJURE_REQUIRE_OK(files.rename("assets/chars", "kept"));
        settle();
        REQUIRE(pipeline.database->find_by_path("assets://backup/robot.ta") == std::optional<asset_id>(robot));

        // The asset comes back to another folder. Nothing says that it is not one more copy, so it is left out,
        // and the message says how to keep either of the two.
        CONJURE_REQUIRE_OK(files.rename("kept", "assets/models"));
        settle();
        CHECK(logs.contains(core::log_level::WARN, "cannot add 'assets://models/robot.ta'"));
        CHECK(logs.contains(
          core::log_level::WARN,
          "which assets://backup/robot.ta has, so the project uses that file"
        ));
        CHECK(logs.contains(
          core::log_level::WARN,
          "If this file is the one to keep, remove the other file and its .meta instead"
        ));

        // Doing that makes it the asset.
        CONJURE_REQUIRE_OK(files.remove_all("assets/backup"));
        settle();
        CHECK(pipeline.database->find_by_path("assets://models/robot.ta") == std::optional<asset_id>(robot));
        CHECK(pipeline.database->status_of(robot) == asset_record_status::OK);
    }

    TEST_CASE("regression - a renamed parent folder leaves the uuid with the asset, not with a backup folder") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        pipeline_fixture &pipeline = fixture.pipeline;
        core::vfs::file_system &files = *pipeline.fileSystem;
        const auto settle = [&fixture] {
            for (u32 update = 0; update < 3; ++update) {
                fixture.tick();
            }
        };
        pipeline.write_source("art/props/robot.ta", "robot");
        pipeline.scan_and_import();
        const asset_id robot = pipeline.id_of("art/props/robot.ta");
        std::string copyFile = "old/robot.ta";
        bool renamed = true;
        SUBCASE("a backup folder with a shorter name, the parent is renamed") {}
        SUBCASE("a backup folder with a shorter name, the parent is copied and the old one deleted later") {
            renamed = false;
        }
        SUBCASE("a copy one folder up, the parent is renamed") {
            copyFile = "robot.ta";
        }
        SUBCASE("a copy one folder up, the parent is copied and the old one deleted later") {
            copyFile = "robot.ta";
            renamed = false;
        }
        copy_outside_editor(files, "assets/art/props/robot.ta", "assets/art/" + copyFile);
        pipeline.write_source("art/" + copyFile, "an old robot");
        CONJURE_REQUIRE_OK(pipeline.database->scan());
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        if (renamed) {
            CONJURE_REQUIRE_OK(files.rename("assets/art", "assets/stage"));
        } else {
            copy_outside_editor(files, "assets/art/props/robot.ta", "assets/stage/props/robot.ta");
            copy_outside_editor(files, "assets/art/" + copyFile, "assets/stage/" + copyFile);
            settle();
            CONJURE_REQUIRE_OK(files.remove_all("assets/art"));
        }
        settle();
        CHECK(pipeline.database->find_by_path("assets://stage/props/robot.ta") == std::optional<asset_id>(robot));
        CHECK(pipeline.database->status_of(robot) == asset_record_status::OK);
        CHECK_FALSE(pipeline.database->find_by_path("assets://stage/" + copyFile).has_value());
        CHECK(text_of(pipeline.cache().read(robot).value().payload) == "robot");
    }

    TEST_CASE("regression - an asset copied to a new folder keeps its uuid against a mirrored backup") {
        // The backup has the old path below its own folder, the folder the asset is copied to has another name.
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        pipeline_fixture &pipeline = fixture.pipeline;
        core::vfs::file_system &files = *pipeline.fileSystem;
        const auto settle = [&fixture] {
            for (u32 update = 0; update < 3; ++update) {
                fixture.tick();
            }
        };
        pipeline.write_source("art/robot.ta", "robot");
        pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id robot = pipeline.id_of("art/robot.ta");
        copy_outside_editor(files, "assets/art/robot.ta", "assets/backup/art/robot.ta");
        settle();
        pipeline.write_source("art/robot.ta", "the robot, painted");
        settle();
        copy_outside_editor(files, "assets/art/robot.ta", "assets/stage/robot.ta");
        settle();
        CONJURE_REQUIRE_OK(files.remove_all("assets/art"));
        settle();
        CHECK(pipeline.database->find_by_path("assets://stage/robot.ta") == std::optional<asset_id>(robot));
        CHECK_FALSE(pipeline.database->find_by_path("assets://backup/art/robot.ta").has_value());
        CHECK(text_of(pipeline.cache().read(robot).value().payload) == "the robot, painted");
    }

    TEST_CASE("regression - an asset renamed in the update that copies its folder keeps its uuid") {
        // The copy kept the asset's file name and the asset kept its folder: the size and write time decide.
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        pipeline_fixture &pipeline = fixture.pipeline;
        core::vfs::file_system &files = *pipeline.fileSystem;
        pipeline.write_source("chars/robot.ta", "robot");
        pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id robot = pipeline.id_of("chars/robot.ta");
        copy_outside_editor(files, "assets/chars/robot.ta", "assets/c/robot.ta");
        move_outside_editor(files, "assets/chars/robot.ta", "assets/chars/hero.ta");
        fixture.tick();
        CHECK(pipeline.database->find_by_path("assets://chars/hero.ta") == std::optional<asset_id>(robot));
        CHECK_FALSE(pipeline.database->find_by_path("assets://c/robot.ta").has_value());
    }

    TEST_CASE("regression - an asset renamed together with a copy of it is told by its size and write time") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        pipeline_fixture &pipeline = fixture.pipeline;
        core::vfs::file_system &files = *pipeline.fileSystem;
        pipeline.write_source("robot.ta", "robot");
        pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id robot = pipeline.id_of("robot.ta");
        copy_outside_editor(files, "assets/robot.ta", "assets/a.ta");
        pipeline.write_source("a.ta", "an old robot");
        move_outside_editor(files, "assets/robot.ta", "assets/robot_new.ta");
        fixture.tick();
        CHECK(pipeline.database->find_by_path("assets://robot_new.ta") == std::optional<asset_id>(robot));
        CHECK_FALSE(pipeline.database->find_by_path("assets://a.ta").has_value());
    }

    TEST_CASE("regression - an asset that is moved to the place of a copy of it keeps its uuid") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        pipeline_fixture &pipeline = fixture.pipeline;
        core::vfs::file_system &files = *pipeline.fileSystem;
        pipeline.write_source("a/robot.ta", "robot");
        pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id robot = pipeline.id_of("a/robot.ta");
        copy_outside_editor(files, "assets/a/robot.ta", "assets/copy/robot.ta");
        SUBCASE("the copy was refused while the editor was open") {
            fixture.tick();
        }
        SUBCASE("the copy was left out by a scan") {
            CONJURE_REQUIRE_OK(pipeline.database->scan());
            CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        }
        // The watcher sees one new name, and a change at the path of the copy.
        move_outside_editor(files, "assets/copy/robot.ta", "assets/copy/other.ta");
        move_outside_editor(files, "assets/a/robot.ta", "assets/copy/robot.ta");
        for (u32 update = 0; update < 3; ++update) {
            fixture.tick();
        }
        CHECK(pipeline.database->find_by_path("assets://copy/robot.ta") == std::optional<asset_id>(robot));
        CHECK(pipeline.database->status_of(robot) == asset_record_status::OK);
        CHECK_FALSE(pipeline.database->find_by_path("assets://copy/other.ta").has_value());
    }

    TEST_CASE("regression - an asset moved to where a copy was before is not taken for that copy at a start") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        pipeline_fixture &pipeline = fixture.pipeline;
        core::vfs::file_system &files = *pipeline.fileSystem;
        pipeline.write_source("a/n1.ta", "robot");
        pipeline.scan_and_import();
        const asset_id robot = pipeline.id_of("a/n1.ta");
        copy_outside_editor(files, "assets/a/n1.ta", "assets/copy/n1.ta");
        CONJURE_REQUIRE_OK(pipeline.database->scan());
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const usize warnings = logs.count(core::log_level::WARN);
        move_outside_editor(files, "assets/copy/n1.ta", "assets/copy/n2.ta");
        fixture.tick();
        CHECK_FALSE(pipeline.database->find_by_path("assets://copy/n1.ta").has_value());
        CHECK(logs.count(core::log_level::WARN) == warnings + 1);   // the copy is refused at its new place

        // With the editor closed, the asset is moved to the folder of its copy.
        move_outside_editor(files, "assets/a/n1.ta", "assets/copy/n1.ta");
        asset_database reopened(files, pipeline.importers, pipeline.manager->types(), &pipeline.jobs);
        CONJURE_REQUIRE_OK(reopened.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(reopened.add_mount("engine", "engine"));
        CONJURE_REQUIRE_OK(reopened.open(".conjure/cache", "test"));
        CONJURE_REQUIRE_OK(reopened.scan());
        CHECK(reopened.find_by_path("assets://copy/n1.ta") == std::optional<asset_id>(robot));
        CHECK(reopened.status_of(robot) == asset_record_status::OK);
    }

    TEST_CASE("regression - an asset moved to where a copy is, with the editor closed, is not taken for the copy") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        pipeline_fixture &pipeline = fixture.pipeline;
        core::vfs::file_system &files = *pipeline.fileSystem;
        pipeline.write_source("a/n1.ta", "robot");
        pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id robot = pipeline.id_of("a/n1.ta");
        copy_outside_editor(files, "assets/a/n1.ta", "assets/copy/n1.ta");
        SUBCASE("a scan had left the copy out") {
            CONJURE_REQUIRE_OK(pipeline.database->scan());
            move_outside_editor(files, "assets/copy/n1.ta", "assets/copy/n2.ta");
            move_outside_editor(files, "assets/a/n1.ta", "assets/copy/n1.ta");
        }
        SUBCASE("the copy was refused in the session, and an export scans before the watcher looks") {
            fixture.tick();
            move_outside_editor(files, "assets/copy/n1.ta", "assets/copy/n2.ta");
            move_outside_editor(files, "assets/a/n1.ta", "assets/copy/n1.ta");
            CONJURE_REQUIRE_OK(pipeline.database->scan());
        }
        asset_database reopened(files, pipeline.importers, pipeline.manager->types(), &pipeline.jobs);
        CONJURE_REQUIRE_OK(reopened.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(reopened.add_mount("engine", "engine"));
        CONJURE_REQUIRE_OK(reopened.open(".conjure/cache", "test"));
        CONJURE_REQUIRE_OK(reopened.scan());
        CHECK(reopened.find_by_path("assets://copy/n1.ta") == std::optional<asset_id>(robot));
        CHECK(reopened.status_of(robot) == asset_record_status::OK);
    }

    TEST_CASE("hot_reload - a copy that is saved while the editor is closed is still known for a copy") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        pipeline_fixture &pipeline = fixture.pipeline;
        core::vfs::file_system &files = *pipeline.fileSystem;
        pipeline.write_source("robot.ta", "robot");
        pipeline.scan_and_import();
        const asset_id robot = pipeline.id_of("robot.ta");
        copy_outside_editor(files, "assets/robot.ta", "assets/robot - Copy.ta");
        CONJURE_REQUIRE_OK(pipeline.database->scan());

        // The copy has the shorter path of the two that carry the uuid at the next start.
        pipeline.write_source("robot - Copy.ta", "the copy, saved");
        move_outside_editor(files, "assets/robot.ta", "assets/characters/heroes/robot.ta");
        asset_database reopened(files, pipeline.importers, pipeline.manager->types(), &pipeline.jobs);
        CONJURE_REQUIRE_OK(reopened.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(reopened.add_mount("engine", "engine"));
        CONJURE_REQUIRE_OK(reopened.open(".conjure/cache", "test"));
        CONJURE_REQUIRE_OK(reopened.scan());
        CHECK(reopened.find_by_path("assets://characters/heroes/robot.ta") == std::optional<asset_id>(robot));
        CHECK(reopened.status_of(robot) == asset_record_status::OK);
    }

    TEST_CASE("regression - a file at the old path takes nothing from a copy that people went on working on") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        pipeline_fixture &pipeline = fixture.pipeline;
        core::vfs::file_system &files = *pipeline.fileSystem;
        const auto settle = [&fixture] {
            for (u32 update = 0; update < 3; ++update) {
                fixture.tick();
            }
        };
        pipeline.write_source("chars/robot.ta", "robot");
        pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id robot = pipeline.id_of("chars/robot.ta");

        // Moved by a copy and a delete, which gives the uuid to the copy. The old version is kept outside.
        copy_outside_editor(files, "assets/chars/robot.ta", "assets/models/robot.ta");
        settle();
        CONJURE_REQUIRE_OK(files.rename("assets/chars", "kept"));
        settle();
        REQUIRE(pipeline.database->find_by_path("assets://models/robot.ta") == std::optional<asset_id>(robot));
        REQUIRE(pipeline.database->was_uuid_taken_from(robot, "assets://chars/robot.ta"));
        std::string at = "assets://models/robot.ta";
        bool remembered = false;

        SUBCASE("it is saved in a later run") {
            CONJURE_REQUIRE_OK(pipeline.database->scan());
            pipeline.write_source("models/robot.ta", "the robot, painted");
            settle();
        }
        SUBCASE("it is saved in the run of the move, with one start in between: a visit to another branch") {
            pipeline.write_source("models/robot.ta", "the robot, painted");
            settle();
            remembered = true;
        }
        SUBCASE("it is not saved") {
            CONJURE_REQUIRE_OK(pipeline.database->scan());
            settle();
            remembered = true;
        }
        SUBCASE("it goes in a later run, and another copy with other content takes the uuid") {
            copy_outside_editor(files, "assets/models/robot.ta", "assets/older/robot.ta");
            pipeline.write_source("older/robot.ta", "an old robot");
            CONJURE_REQUIRE_OK(pipeline.database->scan());
            settle();
            CONJURE_REQUIRE_OK(files.remove_all("assets/models"));
            settle();
            at = "assets://older/robot.ta";
            remembered = true;
        }
        SUBCASE("it is moved in the editor") {
            CONJURE_REQUIRE_OK(pipeline.database->move_asset(robot, "assets://models/hero.ta"));
            settle();
            at = "assets://models/hero.ta";
        }
        const auto start = [&pipeline](asset_database &database) {
            CONJURE_REQUIRE_OK(database.add_mount("assets", "assets"));
            CONJURE_REQUIRE_OK(database.add_mount("engine", "engine"));
            CONJURE_REQUIRE_OK(database.open(".conjure/cache", "test"));
            CONJURE_REQUIRE_OK(database.scan());
            CONJURE_REQUIRE_OK(database.import_stale(pipeline.jobs));
        };
        asset_database later(files, pipeline.importers, pipeline.manager->types(), &pipeline.jobs);
        start(later);
        CHECK(later.was_uuid_taken_from(robot, "assets://chars/robot.ta") == remembered);
        CHECK(later.find_by_path(at) == std::optional<asset_id>(robot));

        CONJURE_REQUIRE_OK(files.rename("kept", "assets/chars"));
        if (!remembered) {
            const core::result<asset_id> refused = later.add_file("assets://chars/robot.ta");
            CONJURE_CHECK_ERROR(refused, assets_error::DUPLICATE_UUID);
            const std::string message = refused.has_value() ? std::string() : refused.get_error().to_string();
            CAPTURE(message);
            CHECK(message.find("which " + at + " has, so the project uses that file") != std::string::npos);
        }
        const usize warnings = logs.count(core::log_level::WARN);
        asset_database last(files, pipeline.importers, pipeline.manager->types(), &pipeline.jobs);
        start(last);
        const std::string expected = remembered ? "assets://chars/robot.ta" : at;
        CHECK(last.find_by_path(expected) == std::optional<asset_id>(robot));
        CHECK(last.status_of(robot) == asset_record_status::OK);
        const bool said = logs.contains(
          core::log_level::WARN,
          "leaves out " + at + ", which had the uuid meanwhile. To keep that file instead, remove "
            "assets://chars/robot.ta and its .meta"
        );
        CHECK(said == remembered);
        CHECK(logs.count(core::log_level::WARN) == warnings + (remembered ? 2 : 1));   // and the file left out
    }

    TEST_CASE("regression - an asset takes its uuid back from a copy that a scan gave it to") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        pipeline_fixture &pipeline = fixture.pipeline;
        core::vfs::file_system &files = *pipeline.fileSystem;
        const auto settle = [&fixture] {
            for (u32 update = 0; update < 3; ++update) {
                fixture.tick();
            }
        };
        pipeline.write_source("chars/robot.ta", "robot");
        pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id robot = pipeline.id_of("chars/robot.ta");
        copy_outside_editor(files, "assets/chars/robot.ta", "assets/backup/robot.ta");
        SUBCASE("the copy was left out by a scan") {
            CONJURE_REQUIRE_OK(pipeline.database->scan());
        }
        SUBCASE("the copy was refused while the editor was open") {
            fixture.tick();
        }
        // The asset goes with its branch, and a project export scans. The copy is the asset then.
        CONJURE_REQUIRE_OK(files.rename("assets/chars", "kept"));
        CONJURE_REQUIRE_OK(pipeline.database->scan());
        REQUIRE(pipeline.database->find_by_path("assets://backup/robot.ta") == std::optional<asset_id>(robot));
        settle();
        CONJURE_REQUIRE_OK(files.rename("kept", "assets/chars"));
        settle();
        CHECK(pipeline.database->find_by_path("assets://chars/robot.ta") == std::optional<asset_id>(robot));
        CHECK(pipeline.database->status_of(robot) == asset_record_status::OK);
        CHECK_FALSE(pipeline.database->find_by_path("assets://backup/robot.ta").has_value());
    }

    TEST_CASE("regression - a .meta that was deleted and is put back imports its source") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        pipeline_fixture &pipeline = fixture.pipeline;
        core::vfs::file_system &files = *pipeline.fileSystem;
        core::result<std::vector<std::byte>> meta = files.read_file("assets/texture.ta.meta");
        CONJURE_REQUIRE_OK(meta);
        CONJURE_REQUIRE_OK(files.remove("assets/texture.ta.meta"));
        fixture.tick();
        REQUIRE(pipeline.database->status_of(fixture.texture) == asset_record_status::IMPORT_FAILED);
        std::string_view content = "pixels v1";
        SUBCASE("the source is as it was") {}
        SUBCASE("the source is saved while the .meta is away") {
            pipeline.write_source("texture.ta", "pixels v2");
            content = "pixels v2";
            fixture.tick();
            REQUIRE(pipeline.database->status_of(fixture.texture) == asset_record_status::IMPORT_FAILED);
        }
        CONJURE_REQUIRE_OK(files.write_file("assets/texture.ta.meta", meta.value()));
        fixture.tick();
        CHECK(fixture.controller.last_report().sourcesReimported == 1);
        CHECK(pipeline.database->status_of(fixture.texture) == asset_record_status::OK);
        CHECK(text_of(pipeline.cache().read(fixture.texture).value().payload) == content);
        fixture.tick();
        CHECK(fixture.controller.last_report().sourcesReimported == 0);
    }

    TEST_CASE("regression - a file that was away only while a scan listed its folder is back in service") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        pipeline_fixture &pipeline = fixture.pipeline;
        core::vfs::file_system &files = *pipeline.fileSystem;
        // Another program writes the file anew. The watcher looks before and after, and never misses it.
        CONJURE_REQUIRE_OK(files.remove("assets/texture.ta"));
        CONJURE_REQUIRE_OK(pipeline.database->scan());
        REQUIRE(pipeline.database->status_of(fixture.texture) == asset_record_status::MISSING_SOURCE);
        pipeline.write_source("texture.ta", "pixels v2");
        fixture.tick();
        CHECK(pipeline.database->status_of(fixture.texture) == asset_record_status::OK);
        CHECK(fixture.controller.last_report().sourcesReimported == 1);
        CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.textureHandle.get<test_asset>()).content == "pixels v2");
        CHECK(logs.count(core::log_level::WARN) == 0);

        // The same for a file that no scan has seen: the watcher knew it, and it is reported as changed. A copy
        // that was refused is not asked again each time it is saved.
        pipeline.write_source("late.ta", "late");
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        pipeline.write_source("late.ta", "late, written anew");
        fixture.tick();
        CHECK(pipeline.database->find_by_path("assets://late.ta").has_value());
        copy_outside_editor(files, "assets/texture.ta", "assets/copy of texture.ta");
        fixture.tick();
        CHECK(logs.count(core::log_level::WARN) == 1);
        pipeline.write_source("copy of texture.ta", "edited");
        fixture.tick();
        CHECK(logs.count(core::log_level::WARN) == 1);
    }

    TEST_CASE("regression - a load that failed is asked again when a scan took the returned file up first") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        pipeline_fixture &pipeline = fixture.pipeline;
        core::vfs::file_system &files = *pipeline.fileSystem;
        pipeline.write_source("rock.ta", "rock");
        pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id rock = pipeline.id_of("rock.ta");
        CONJURE_REQUIRE_OK(files.create_directories("away"));
        move_outside_editor(files, "assets/rock.ta", "away/rock.ta");
        fixture.tick();
        const asset_handle handle = pipeline.manager->load(rock);
        pipeline.manager->flush();
        REQUIRE(handle.state() == asset_state::FAILED);

        // The file is back, and an export scans before the watcher has reported it.
        move_outside_editor(files, "away/rock.ta", "assets/rock.ta");
        CONJURE_REQUIRE_OK(pipeline.database->scan());
        REQUIRE(pipeline.database->stale_ids().empty());
        fixture.tick();
        CHECK(fixture.controller.last_report().sourcesReimported == 0);
        CHECK(handle.state() == asset_state::LOADED);
        CHECK(CONJURE_REQUIRE_NOT_NULL(handle.get<test_asset>()).content == "rock");
    }

    TEST_CASE("regression - an asset moved to the path of a copy that a scan had left out keeps its record") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        pipeline_fixture &pipeline = fixture.pipeline;
        core::vfs::file_system &files = *pipeline.fileSystem;
        pipeline.write_source("prop.ta", "prop");
        pipeline.scan_and_import();
        const asset_id prop = pipeline.id_of("prop.ta");
        copy_outside_editor(files, "assets/prop.ta", "assets/kept/prop.ta");
        CONJURE_REQUIRE_OK(pipeline.database->scan());
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());

        // The copy is deleted, and later the asset is moved to where it was.
        CONJURE_REQUIRE_OK(files.remove("assets/kept/prop.ta"));
        CONJURE_REQUIRE_OK(files.remove("assets/kept/prop.ta.meta"));
        fixture.tick();
        fixture.tick();
        move_outside_editor(files, "assets/prop.ta", "assets/kept/prop.ta");
        CHECK(fixture.tick() == 0);
        CHECK(pipeline.database->find_by_path("assets://kept/prop.ta") == std::optional<asset_id>(prop));
        CHECK(pipeline.database->status_of(prop) == asset_record_status::OK);
    }

    TEST_CASE("regression - an asset that takes its uuid back from a copy reads its own side files again") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        pipeline_fixture &pipeline = fixture.pipeline;
        core::vfs::file_system &files = *pipeline.fileSystem;
        CONJURE_REQUIRE_OK(files.create_directories("assets/chars"));
        CONJURE_REQUIRE_OK(files.write_file("assets/chars/robot.bin", bytes_of("old paint")));
        pipeline.write_source("chars/robot.ta", "side robot.bin\nrobot");
        pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id robot = pipeline.id_of("chars/robot.ta");
        const auto cached = [&pipeline, &robot] {
            const core::result<cooked_blob> blob = pipeline.cache().read(robot);
            return blob.has_value() ? text_of(blob.value().payload) : std::string("nothing");
        };

        // The folder is copied beside, then the model is painted anew. The model's own text stays as it was.
        CONJURE_REQUIRE_OK(files.create_directories("assets/backup"));
        CONJURE_REQUIRE_OK(files.write_file("assets/backup/robot.bin", bytes_of("old paint")));
        copy_outside_editor(files, "assets/chars/robot.ta", "assets/backup/robot.ta");
        fixture.tick();
        CONJURE_REQUIRE_OK(files.write_file("assets/chars/robot.bin", bytes_of("new paint")));
        fixture.tick();
        REQUIRE(cached().ends_with("|new paint"));

        // A branch without the folder is checked out: the copy is the asset there, with the old paint.
        CONJURE_REQUIRE_OK(files.rename("assets/chars", "kept"));
        for (u32 update = 0; update < 3; ++update) {
            fixture.tick();
        }
        REQUIRE(pipeline.database->find_by_path("assets://backup/robot.ta") == std::optional<asset_id>(robot));
        REQUIRE(cached().ends_with("|old paint"));

        CONJURE_REQUIRE_OK(files.rename("kept", "assets/chars"));
        SUBCASE("while the editor is open") {
            for (u32 update = 0; update < 3; ++update) {
                fixture.tick();
            }
            REQUIRE(pipeline.database->find_by_path("assets://chars/robot.ta") == std::optional<asset_id>(robot));
            CHECK(cached().ends_with("|new paint"));

            // And the next edit of its side file reaches it.
            CONJURE_REQUIRE_OK(files.write_file("assets/chars/robot.bin", bytes_of("third paint")));
            fixture.tick();
            CHECK(cached().ends_with("|third paint"));
        }
        SUBCASE("while the editor is closed") {
            asset_database reopened(files, pipeline.importers, pipeline.manager->types(), &pipeline.jobs);
            CONJURE_REQUIRE_OK(reopened.add_mount("assets", "assets"));
            CONJURE_REQUIRE_OK(reopened.add_mount("engine", "engine"));
            CONJURE_REQUIRE_OK(reopened.open(".conjure/cache", "test"));
            CONJURE_REQUIRE_OK(reopened.scan());
            CONJURE_REQUIRE_OK(reopened.import_stale(pipeline.jobs));
            REQUIRE(reopened.find_by_path("assets://chars/robot.ta") == std::optional<asset_id>(robot));
            const core::result<cooked_blob> blob = reopened.cache()->read(robot);
            CONJURE_REQUIRE_OK(blob);
            CHECK(text_of(blob.value().payload).ends_with("|new paint"));
            CHECK(reopened.owners_of_side_file("assets://chars/robot.bin") == std::vector<asset_id>{robot});
            CHECK(reopened.owners_of_side_file("assets://backup/robot.bin").empty());
        }
    }

    TEST_CASE("regression - code sweep F299 a refused copy waits while the asset's meta is still at its path") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        pipeline_fixture &pipeline = fixture.pipeline;
        pipeline.write_source("prop.ta", "prop");
        pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id prop = pipeline.id_of("prop.ta");

        copy_outside_editor(*pipeline.fileSystem, "assets/prop.ta", "assets/kept/prop.ta");
        CHECK(fixture.tick() == 0);
        CHECK(logs.count(core::log_level::WARN) == 1);

        // A tool writes prop.ta anew. It deletes the file first and takes its time, longer than the watcher
        // needs to report the removal and to ask the copy. The meta beside the missing file says the asset is
        // not gone, so the copy is left where it is.
        CONJURE_REQUIRE_OK(pipeline.fileSystem->remove("assets/prop.ta"));
        for (u32 pass = 0; pass < 3; ++pass) {
            CAPTURE(pass);
            CHECK(fixture.tick() == 0);
            CHECK(pipeline.database->find_by_path("assets://prop.ta") == std::optional<asset_id>(prop));
            CHECK(pipeline.database->status_of(prop) == asset_record_status::MISSING_SOURCE);
            CHECK_FALSE(pipeline.database->find_by_path("assets://kept/prop.ta").has_value());
        }

        // The file is written, and the asset is where it was, with what the tool wrote.
        pipeline.write_source("prop.ta", "prop, written anew");
        fixture.tick();
        CHECK(pipeline.database->find_by_path("assets://prop.ta") == std::optional<asset_id>(prop));
        CHECK(pipeline.database->status_of(prop) == asset_record_status::OK);
        CHECK_FALSE(pipeline.database->find_by_path("assets://kept/prop.ta").has_value());
        core::result<asset_handle> loaded = pipeline.manager->load_blocking(prop);
        CONJURE_REQUIRE_OK(loaded);
        CHECK(CONJURE_REQUIRE_NOT_NULL(loaded.value().get<test_asset>()).content == "prop, written anew");
        CHECK(logs.count(core::log_level::WARN) == 1);
    }

    TEST_CASE("regression - #369 a repaired meta restores the original and retries its part without a scan") {
        reload_fixture fixture = {};
        auto &pipeline = fixture.pipeline;
        auto &database = *pipeline.database;
        auto &files = *pipeline.fileSystem;
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        pipeline.write_source("robot.ta", "dep-path texture.ta\nsub Body\nrobot");
        pipeline.scan_and_import();
        const auto robot = pipeline.id_of("robot.ta");
        const auto body = pipeline.id_of("robot.ta#Body");
        const auto meta = files.read_file("assets/robot.ta.meta");
        CONJURE_REQUIRE_OK(meta);
        CONJURE_REQUIRE_OK(files.write_file("assets/robot.ta.meta", bytes_of("<<<<<<< ours\n")));
        CONJURE_REQUIRE_OK(database.scan());
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const auto transient = pipeline.id_of("robot.ta");
        REQUIRE(database.status_of(transient) == asset_record_status::META_INVALID);
        const auto handle = pipeline.manager->load(body);
        pipeline.manager->flush();
        REQUIRE(handle.state() == asset_state::FAILED);
        REQUIRE(CONJURE_REQUIRE_NOT_NULL(pipeline.manager->last_error(body)).is(assets_error::NOT_FOUND));
        pipeline.write_source("copy.ta", "sub Body\ncopy");
        CONJURE_REQUIRE_OK(files.write_file("assets/copy.ta.meta", meta.value()));
        fixture.tick();
        CHECK_FALSE(database.find_by_path("assets://copy.ta").has_value());

        std::string expected = "Body:robot";
        SUBCASE("an in-place fix produces identical blobs") {
            CHECK(database.status_of(robot) == asset_record_status::MISSING_SOURCE);
        }
        SUBCASE("a sidecar replaced in two steps and a changed source") {
            CONJURE_REQUIRE_OK(files.remove("assets/robot.ta.meta"));
            fixture.tick();
            fixture.tick();   // the refused copy is asked again while the sidecar is absent
            CHECK_FALSE(files.exists("assets/robot.ta.meta"));
            CHECK_FALSE(database.find_by_path("assets://copy.ta").has_value());
            CHECK(database.status_of(robot) == asset_record_status::MISSING_SOURCE);
            pipeline.write_source("robot.ta", "dep-path texture.ta\nsub Body\nupdated");
            expected = "Body:updated";
        }
        CONJURE_REQUIRE_OK(files.write_file("assets/robot.ta.meta", meta.value()));
        fixture.tick();
        CHECK_FALSE(database.contains(transient));
        CHECK(pipeline.id_of("robot.ta") == robot);
        CHECK(pipeline.id_of("robot.ta#Body") == body);
        CHECK(database.status_of(robot) == asset_record_status::OK);
        CHECK(database.status_of(body) == asset_record_status::OK);
        CHECK(database.dependencies_of(robot) == std::vector<asset_id>{fixture.texture});
        CHECK_FALSE(database.find_by_path("assets://copy.ta").has_value());
        REQUIRE(handle.state() == asset_state::LOADED);
        CHECK(CONJURE_REQUIRE_NOT_NULL(handle.get<test_asset>()).content == expected);
        CHECK(fixture.tick() == 0);
        CHECK(fixture.controller.last_report().sourcesReimported == 0);
    }

    TEST_CASE("regression - #369 a repaired copy gains its own primary and parts at the next stable change") {
        reload_fixture fixture = {};
        auto &pipeline = fixture.pipeline;
        auto &database = *pipeline.database;
        auto &files = *pipeline.fileSystem;
        pipeline.write_source("robot.ta", "sub Body\nrobot");
        pipeline.scan_and_import();
        const auto robot = pipeline.id_of("robot.ta");
        const auto body = pipeline.id_of("robot.ta#Body");
        copy_outside_editor(files, "assets/robot.ta", "assets/copy.ta");
        CONJURE_REQUIRE_OK(database.scan());
        const auto transient = pipeline.id_of("copy.ta");
        REQUIRE(database.status_of(transient) == asset_record_status::DUPLICATE_UUID);
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        auto meta = database.read_meta(robot);
        CONJURE_REQUIRE_OK(meta);
        REQUIRE(meta.value().subAssets.size() == 1);
        meta.value().id = test_id(781);
        meta.value().subAssets.front().id = test_id(782);
        CONJURE_REQUIRE_OK(write_asset_meta(files, "assets/copy.ta.meta", meta.value()));
        fixture.tick();
        CHECK_FALSE(database.contains(transient));
        CHECK(pipeline.id_of("copy.ta") == test_id(781));
        CHECK(pipeline.id_of("copy.ta#Body") == test_id(782));
        CHECK(pipeline.id_of("robot.ta") == robot);
        CHECK(pipeline.id_of("robot.ta#Body") == body);
        CHECK(fixture.controller.last_report().sourcesReimported == 1);
    }

    TEST_CASE("regression - #369 a copy set aside by a scan waits through a missing meta") {
        pipeline_fixture pipeline(PROBED_DATABASE);
        auto &files = *pipeline.fileSystem;
        auto &database = *pipeline.database;
        scripted_file_watcher watcher = {};
        hot_reload_controller controller(database, *pipeline.manager, watcher, pipeline.jobs);
        pipeline.write_source("robot.ta", "robot");
        pipeline.scan_and_import();
        copy_outside_editor(files, "assets/robot.ta", "assets/copy.ta");
        SUBCASE("a retry queued before an export scanned the copy") {
            watcher.queue(file_change_kind::ADDED, "assets/copy.ta");
            controller.update();
            REQUIRE_FALSE(database.find_by_path("assets://copy.ta").has_value());
        }
        SUBCASE("an added source reported after a scan") {
            watcher.queue(file_change_kind::ADDED, "assets/copy.ta");
        }
        CONJURE_REQUIRE_OK(database.scan());
        const auto transient = pipeline.id_of("copy.ta");
        REQUIRE(database.status_of(transient) == asset_record_status::DUPLICATE_UUID);
        pipeline.probe.reset_counts();
        CONJURE_REQUIRE_OK(files.remove("assets/copy.ta.meta"));
        watcher.queue(file_change_kind::REMOVED, "assets/copy.ta.meta");
        controller.update();
        controller.update();
        CHECK_FALSE(files.exists("assets/copy.ta.meta"));
        CHECK(pipeline.probe.count(probe_file_system::operation::WRITE_FILE_ATOMIC, ".meta") == 0);
        CHECK(pipeline.id_of("copy.ta") == transient);
    }

    TEST_CASE("regression - #369 only the stable meta can give a scanned copy a different uuid") {
        for (const bool delayed : {false, true}) {
            for (const bool malformed : {false, true}) {
                CAPTURE(delayed);
                CAPTURE(malformed);
                pipeline_fixture pipeline = {};
                auto &files = *pipeline.fileSystem;
                auto &database = *pipeline.database;
                scripted_file_watcher watcher = {};
                hot_reload_controller controller(database, *pipeline.manager, watcher, pipeline.jobs);
                pipeline.write_source("robot.ta", "robot");
                pipeline.scan_and_import();
                const auto robot = pipeline.id_of("robot.ta");
                copy_outside_editor(files, "assets/robot.ta", "assets/copy.ta");
                watcher.queue(file_change_kind::ADDED, "assets/copy.ta");
                if (delayed) {
                    controller.update();   // the controller remembers the refused copy before the scan
                }
                CONJURE_REQUIRE_OK(database.scan());
                const auto transient = pipeline.id_of("copy.ta");
                REQUIRE(database.status_of(transient) == asset_record_status::DUPLICATE_UUID);
                if (delayed) {
                    CONJURE_REQUIRE_OK(files.remove("assets/copy.ta.meta"));
                    watcher.queue(file_change_kind::REMOVED, "assets/copy.ta.meta");
                    controller.update();   // ask the refused copy on the next pass
                }
                conjure::testing::log_capture logs = {};
                auto meta = database.read_meta(robot);
                CONJURE_REQUIRE_OK(meta);
                meta.value().id = test_id(785);
                const std::string intermediate = malformed ? "{" : serialize_asset_meta(meta.value());
                CONJURE_REQUIRE_OK(files.write_file("assets/copy.ta.meta", bytes_of(intermediate)));
                controller.update();   // a delayed retry or an ADDED source, no stable meta yet
                CHECK(logs.count(core::log_level::WARN) == 0);
                CHECK(logs.count(core::log_level::ERR) == 0);
                CHECK(controller.last_report().sourcesReimported == 0);
                CHECK(pipeline.id_of("copy.ta") == transient);
                CHECK_FALSE(database.contains(test_id(785)));
                const auto stillWriting = files.read_text_file("assets/copy.ta.meta");
                CONJURE_REQUIRE_OK(stillWriting);
                CHECK(stillWriting.value() == intermediate);

                meta.value().id = test_id(786);
                CONJURE_REQUIRE_OK(write_asset_meta(files, "assets/copy.ta.meta", meta.value()));
                watcher.queue(delayed ? file_change_kind::ADDED : file_change_kind::MODIFIED, "assets/copy.ta.meta");
                controller.update();
                CHECK(pipeline.id_of("copy.ta") == test_id(786));
                CHECK(database.status_of(test_id(786)) == asset_record_status::OK);
                CHECK_FALSE(database.contains(test_id(785)));
                CHECK_FALSE(database.contains(transient));
                CHECK(pipeline.id_of("robot.ta") == robot);
                CHECK(controller.last_report().sourcesReimported == 1);
            }
        }
    }

    TEST_CASE("regression - #369 a queued source can still take up a move with the same refused uuid") {
        pipeline_fixture pipeline = {};
        auto &files = *pipeline.fileSystem;
        auto &database = *pipeline.database;
        scripted_file_watcher watcher = {};
        hot_reload_controller controller(database, *pipeline.manager, watcher, pipeline.jobs);
        pipeline.write_source("robot.ta", "robot");
        pipeline.scan_and_import();
        const auto robot = pipeline.id_of("robot.ta");
        copy_outside_editor(files, "assets/robot.ta", "assets/copy.ta");
        CONJURE_REQUIRE_OK(database.scan());
        const auto transient = pipeline.id_of("copy.ta");
        REQUIRE(database.status_of(transient) == asset_record_status::DUPLICATE_UUID);
        CONJURE_REQUIRE_OK(files.remove("assets/copy.ta"));
        CONJURE_REQUIRE_OK(files.remove("assets/copy.ta.meta"));
        move_outside_editor(files, "assets/robot.ta", "assets/copy.ta");
        watcher.queue(file_change_kind::ADDED, "assets/copy.ta");
        watcher.queue(file_change_kind::REMOVED, "assets/robot.ta");
        watcher.queue(file_change_kind::REMOVED, "assets/robot.ta.meta");
        controller.update();
        CHECK_FALSE(database.contains(transient));
        CHECK(pipeline.id_of("copy.ta") == robot);
        CHECK(database.status_of(robot) == asset_record_status::OK);
    }

    TEST_CASE("regression - #369 a second stable change retries a failed importer write") {
        pipeline_fixture pipeline(PROBED_DATABASE);
        auto &files = *pipeline.fileSystem;
        auto &database = *pipeline.database;
        scripted_file_watcher watcher = {};
        hot_reload_controller controller(database, *pipeline.manager, watcher, pipeline.jobs);
        pipeline.write_source("robot.ta", "robot");
        CONJURE_REQUIRE_OK(files.write_file("assets/robot.ta.meta", bytes_of("{")));
        CONJURE_REQUIRE_OK(database.scan());
        const auto transient = pipeline.id_of("robot.ta");
        asset_meta repaired = {};
        repaired.id = test_id(787);
        CONJURE_REQUIRE_OK(write_asset_meta(files, "assets/robot.ta.meta", repaired));
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        pipeline.probe.fail_call(probe_file_system::operation::WRITE_FILE_ATOMIC, "robot.ta.meta", 1);
        watcher.queue(file_change_kind::MODIFIED, "assets/robot.ta.meta");
        controller.update();
        CHECK(pipeline.id_of("robot.ta") == transient);
        CHECK_FALSE(database.contains(repaired.id));
        CHECK(controller.last_report().sourcesReimported == 0);
        CHECK(logs.count(core::log_level::ERR) == 1);
        CONJURE_REQUIRE_OK(write_asset_meta(files, "assets/robot.ta.meta", repaired));
        watcher.queue(file_change_kind::MODIFIED, "assets/robot.ta.meta");
        controller.update();
        CHECK(pipeline.id_of("robot.ta") == repaired.id);
        CHECK(database.status_of(repaired.id) == asset_record_status::OK);
        CHECK(controller.last_report().sourcesReimported == 1);
        CHECK(logs.count(core::log_level::ERR) == 1);
    }

    TEST_CASE("regression - #369 a stable broken repair is diagnosed once and a vanished meta is never created") {
        using operation = probe_file_system::operation;
        pipeline_fixture pipeline(PROBED_DATABASE);
        auto &files = *pipeline.fileSystem;
        auto &database = *pipeline.database;
        polling_file_watcher watcher(pipeline.probe, pipeline.jobs, 0.0);
        hot_reload_controller controller(database, *pipeline.manager, watcher, pipeline.jobs);
        pipeline.write_source("robot.ta", "robot");
        CONJURE_REQUIRE_OK(files.write_file("assets/robot.ta.meta", bytes_of("{")));
        CONJURE_REQUIRE_OK(database.scan());
        const auto transient = pipeline.id_of("robot.ta");
        watcher.add_root("assets");
        CONJURE_REQUIRE_OK(watcher.snapshot());
        pipeline.probe.reset_counts();
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        // Each update polls once. A second scan of an intermediate write would make it stable.
        for (const auto text : {"{\"", "{\"schema\"", "{\"schema\":"}) {
            CONJURE_REQUIRE_OK(files.write_file("assets/robot.ta.meta", bytes_of(text)));
            controller.update();
            CHECK(logs.count(core::log_level::WARN) == 0);
            CHECK(logs.count(core::log_level::ERR) == 0);
        }
        controller.update();
        CHECK(logs.contains(core::log_level::ERR, "robot.ta.meta"));
        for (u32 pass = 0; pass < 3; ++pass) {
            controller.update();
        }
        CHECK(logs.count(core::log_level::WARN) == 0);
        CHECK(logs.count(core::log_level::ERR) == 1);
        CHECK(pipeline.id_of("robot.ta") == transient);

        // The file disappeared after the watcher queued the change but before the controller saw it.
        asset_meta repaired = {};
        repaired.id = test_id(369);
        repaired.importerId = std::string(test_importer::ID);
        CONJURE_REQUIRE_OK(write_asset_meta(files, "assets/robot.ta.meta", repaired));
        CONJURE_REQUIRE_OK(watcher.scan_now());
        CONJURE_REQUIRE_OK(watcher.scan_now());
        CONJURE_REQUIRE_OK(files.remove("assets/robot.ta.meta"));
        controller.update();
        CHECK_FALSE(files.exists("assets/robot.ta.meta"));
        CHECK(pipeline.probe.count(operation::WRITE_FILE_ATOMIC, ".meta") == 0);
        CHECK(pipeline.id_of("robot.ta") == transient);
        CONJURE_REQUIRE_OK(write_asset_meta(files, "assets/robot.ta.meta", repaired));
        CONJURE_REQUIRE_OK(watcher.scan_now());
        CONJURE_REQUIRE_OK(watcher.scan_now());
        controller.update();
        CHECK(pipeline.id_of("robot.ta") == repaired.id);
        CHECK(controller.last_report().sourcesReimported == 1);
    }

    TEST_CASE("regression - code sweep F299 a refused copy waits while the asset's meta cannot be read") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        pipeline_fixture &pipeline = fixture.pipeline;
        pipeline.write_source("prop.ta", "prop");
        pipeline.write_source("other.ta", "other");
        pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id prop = pipeline.id_of("prop.ta");
        const std::string meta = pipeline.fileSystem->read_text_file("assets/prop.ta.meta").value();

        // A merge leaves its conflict markers in the meta, and the last good version of the model and its meta
        // is put beside it.
        const std::string conflicted = "<<<<<<< ours\n" + meta + "=======\n" + meta + ">>>>>>> theirs\n";
        CONJURE_REQUIRE_OK(pipeline.fileSystem->write_file("assets/prop.ta.meta", bytes_of(conflicted)));
        bool startedWithConflict = false;
        SUBCASE("the conflict arrives while the editor is open") {
            fixture.tick();
        }
        SUBCASE("the editor is started with the conflict") {
            // The scan of that start sets the asset's records aside as missing, although its source is there.
            CONJURE_REQUIRE_OK(pipeline.database->scan());
            CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
            REQUIRE(pipeline.database->status_of(prop) == asset_record_status::MISSING_SOURCE);
            startedWithConflict = true;
        }
        pipeline.write_source("kept/prop.ta", "prop");
        CONJURE_REQUIRE_OK(pipeline.fileSystem->write_file("assets/kept/prop.ta.meta", bytes_of(meta)));
        fixture.tick();
        CHECK(pipeline.database->asset_path_of(prop) == std::optional<std::string>("assets://prop.ta"));
        CHECK_FALSE(pipeline.database->find_by_path("assets://kept/prop.ta").has_value());

        // Another file is removed, which asks the refused copies again: the asset is where it was, so the copy
        // still waits, however long the conflict stays.
        CONJURE_REQUIRE_OK(pipeline.fileSystem->remove("assets/other.ta"));
        CONJURE_REQUIRE_OK(pipeline.fileSystem->remove("assets/other.ta.meta"));
        for (u32 pass = 0; pass < 3; ++pass) {
            CAPTURE(pass);
            fixture.tick();
            CHECK(pipeline.database->asset_path_of(prop) == std::optional<std::string>("assets://prop.ta"));
            CHECK_FALSE(pipeline.database->find_by_path("assets://kept/prop.ta").has_value());
        }

        // The meta is repaired: the asset is the one it was, and it loads. (Records that a start set aside for
        // an unreadable meta are taken up again by the scan of the next start.)
        CONJURE_REQUIRE_OK(pipeline.fileSystem->write_file("assets/prop.ta.meta", bytes_of(meta)));
        fixture.tick();
        fixture.tick();
        if (startedWithConflict) {
            CONJURE_REQUIRE_OK(pipeline.database->scan());
        }
        CHECK(pipeline.database->find_by_path("assets://prop.ta") == std::optional<asset_id>(prop));
        CHECK(pipeline.database->status_of(prop) == asset_record_status::OK);
        const std::optional<asset_id> copy = pipeline.database->find_by_path("assets://kept/prop.ta");
        CHECK((!copy.has_value() || *copy != prop));   // (a scan lists a left-out copy under an id of its own)
        core::result<asset_handle> loaded = pipeline.manager->load_blocking(prop);
        CONJURE_REQUIRE_OK(loaded);
        CHECK(CONJURE_REQUIRE_NOT_NULL(loaded.value().get<test_asset>()).content == "prop");
    }

    TEST_CASE("regression - code sweep F299 a rename reported in two halves leaves an older copy refused") {
        pipeline_fixture pipeline = {};
        conjure::testing::log_capture logs = {};
        scripted_file_watcher watcher = {};
        hot_reload_controller controller(*pipeline.database, *pipeline.manager, watcher, pipeline.jobs);
        pipeline.write_source("a.ta", "one");
        pipeline.scan_and_import();
        const asset_id id = pipeline.id_of("a.ta");

        copy_outside_editor(*pipeline.fileSystem, "assets/a.ta", "assets/c.ta");
        watcher.queue(file_change_kind::ADDED, "assets/c.ta");
        watcher.queue(file_change_kind::ADDED, "assets/c.ta.meta");
        controller.update();
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK_FALSE(pipeline.database->find_by_path("assets://c.ta").has_value());

        // a.ta is renamed to b.ta while a watcher pass is half way through the folder: that pass misses the old
        // name and was past the new one already. The old name is reported gone one pass before the new name is
        // reported added, and for that one pass the asset looks deleted.
        move_outside_editor(*pipeline.fileSystem, "assets/a.ta", "assets/b.ta");
        watcher.queue(file_change_kind::REMOVED, "assets/a.ta");
        watcher.queue(file_change_kind::REMOVED, "assets/a.ta.meta");
        controller.update();
        CHECK(pipeline.database->status_of(id) == asset_record_status::MISSING_SOURCE);
        CHECK_FALSE(pipeline.database->find_by_path("assets://c.ta").has_value());

        // The renamed file is the asset. The copy is asked in this pass, after the new name was seen.
        watcher.queue(file_change_kind::ADDED, "assets/b.ta");
        watcher.queue(file_change_kind::ADDED, "assets/b.ta.meta");
        for (u32 pass = 0; pass < 3; ++pass) {
            CAPTURE(pass);
            controller.update();
            CHECK(pipeline.database->find_by_path("assets://b.ta") == std::optional<asset_id>(id));
            CHECK_FALSE(pipeline.database->find_by_path("assets://c.ta").has_value());
            CHECK(pipeline.database->status_of(id) == asset_record_status::OK);
        }
        CHECK(logs.count(core::log_level::WARN) == 1);
    }

    TEST_CASE("regression - code sweep F299 a moved meta that lacks a sub-asset the records know gets it back") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        pipeline_fixture &pipeline = fixture.pipeline;
        pipeline.write_source("robot.ta", "sub Body\nrobot");
        pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id robot = pipeline.id_of("robot.ta");
        const asset_id body = pipeline.id_of("robot.ta#Body");

        // The model is moved while its first import runs. The import ends after the move and writes the uuid of
        // the mesh into a meta at the old place; the meta that travelled is the one from before, with no mesh.
        asset_meta travelled = pipeline.database->read_meta(robot).value();
        REQUIRE(travelled.subAssets.size() == 1);
        travelled.subAssets.clear();
        CONJURE_REQUIRE_OK(pipeline.fileSystem->remove("assets/robot.ta"));
        CONJURE_REQUIRE_OK(pipeline.fileSystem->remove("assets/robot.ta.meta"));
        CONJURE_REQUIRE_OK(pipeline.fileSystem->write_file("assets/parts/robot.ta", bytes_of("sub Body\nrobot")));
        CONJURE_REQUIRE_OK(write_asset_meta(*pipeline.fileSystem, "assets/parts/robot.ta.meta", travelled));
        fixture.tick();
        CHECK(pipeline.database->find_by_path("assets://parts/robot.ta") == std::optional<asset_id>(robot));
        CHECK(pipeline.database->find_by_path("assets://parts/robot.ta#Body") == std::optional<asset_id>(body));

        // The record of the mesh went along, and the meta says so again: a scene that uses the mesh keeps it.
        core::result<asset_meta> completed = read_asset_meta(*pipeline.fileSystem, "assets/parts/robot.ta.meta");
        CONJURE_REQUIRE_OK(completed);
        REQUIRE(completed.value().subAssets.size() == 1);
        CHECK(completed.value().subAssets[0].subPath == "Body");
        CHECK(completed.value().subAssets[0].id == body);

        // The next start takes the sub-assets from the meta alone.
        fixture.tick();
        pipeline.scan_and_import();
        CHECK(pipeline.database->find_by_path("assets://parts/robot.ta#Body") == std::optional<asset_id>(body));
        CHECK(pipeline.database->status_of(robot) == asset_record_status::OK);
        CHECK(pipeline.database->status_of(body) == asset_record_status::OK);
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("regression - code sweep F299 a model moved before its side file follows that file") {
        reload_fixture fixture = {};
        pipeline_fixture &pipeline = fixture.pipeline;
        CONJURE_REQUIRE_OK(pipeline.fileSystem->write_file("assets/robot.bin", bytes_of("mesh")));
        pipeline.write_source("robot.ta", "side robot.bin\nrobot");
        pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id robot = pipeline.id_of("robot.ta");
        REQUIRE(pipeline.database->owners_of_side_file("assets://robot.bin") == std::vector<asset_id>{robot});

        // The model first. Its side file still answers at the old place, so its cached files are in order.
        move_outside_editor(*pipeline.fileSystem, "assets/robot.ta", "assets/chars/robot.ta");
        fixture.tick();
        CHECK(fixture.controller.last_report().sourcesReimported == 0);
        CHECK(pipeline.database->find_by_path("assets://chars/robot.ta") == std::optional<asset_id>(robot));

        // The side file a few seconds later. It is a file of the project like any other, with a record of its
        // own. The model read it at the old place: it is imported, and finds the file beside it again.
        SUBCASE("the side file alone") {
            CONJURE_REQUIRE_OK(pipeline.fileSystem->rename("assets/robot.bin", "assets/chars/robot.bin"));
        }
        SUBCASE("the side file with its meta") {
            move_outside_editor(*pipeline.fileSystem, "assets/robot.bin", "assets/chars/robot.bin");
        }
        fixture.tick();
        CHECK(fixture.controller.last_report().sourcesReimported == 1);
        CHECK(pipeline.database->status_of(robot) == asset_record_status::OK);
        CHECK(pipeline.database->owners_of_side_file("assets://chars/robot.bin") == std::vector<asset_id>{robot});
        CHECK(pipeline.database->owners_of_side_file("assets://robot.bin").empty());

        // An edit of the moved file reaches the model.
        CONJURE_REQUIRE_OK(pipeline.fileSystem->write_file("assets/chars/robot.bin", bytes_of("mesh, edited")));
        fixture.tick();
        CHECK(fixture.controller.last_report().sourcesReimported == 1);
        REQUIRE(pipeline.cache().contains(robot));
        CHECK(text_of(pipeline.cache().read(robot).value().payload) == "robot|mesh, edited");
    }

    TEST_CASE("regression - code sweep F299 a model whose folder changes only letter case reads its side file there") {
        pipeline_fixture pipeline = {};
        scripted_file_watcher watcher = {};
        hot_reload_controller controller(*pipeline.database, *pipeline.manager, watcher, pipeline.jobs);
        CONJURE_REQUIRE_OK(pipeline.fileSystem->write_file("assets/Props/robot.bin", bytes_of("mesh")));
        pipeline.write_source("Props/robot.ta", "side robot.bin\nrobot");
        pipeline.scan_and_import();
        const asset_id robot = pipeline.id_of("Props/robot.ta");
        REQUIRE(pipeline.database->owners_of_side_file("assets://Props/robot.bin") == std::vector<asset_id>{robot});

        // Props is renamed to props on a disk that ignores case: both spellings answer afterwards, which two
        // folders stand in for here. The model's recorded side file still reads, so its cached files are in
        // order, and it is imported all the same: it has to know the file under the name that is reported
        // from now on, or an edit of props/robot.bin would not reach it.
        copy_outside_editor(*pipeline.fileSystem, "assets/Props/robot.bin", "assets/props/robot.bin");
        copy_outside_editor(*pipeline.fileSystem, "assets/Props/robot.ta", "assets/props/robot.ta");
        for (const std::string_view name : {"robot.bin", "robot.bin.meta", "robot.ta", "robot.ta.meta"}) {
            watcher.queue(file_change_kind::ADDED, "assets/props/" + std::string(name));
        }
        for (const std::string_view name : {"robot.bin", "robot.bin.meta", "robot.ta", "robot.ta.meta"}) {
            watcher.queue(file_change_kind::REMOVED, "assets/Props/" + std::string(name));
        }
        controller.update();
        CHECK(pipeline.database->find_by_path("assets://props/robot.ta") == std::optional<asset_id>(robot));
        CHECK_FALSE(pipeline.database->find_by_path("assets://Props/robot.ta").has_value());
        CHECK(pipeline.database->status_of(robot) == asset_record_status::OK);
        CHECK(controller.last_report().sourcesReimported == 1);
        CHECK(pipeline.database->owners_of_side_file("assets://props/robot.bin") == std::vector<asset_id>{robot});
        CHECK(pipeline.database->owners_of_side_file("assets://Props/robot.bin").empty());

        controller.update();
        CHECK(controller.last_report().sourcesReimported == 0);
    }

    TEST_CASE("hot_reload - a renamed folder keeps its records, its sub-assets and its dependency cycle") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        pipeline_fixture &pipeline = fixture.pipeline;
        const std::array<std::string_view, 4> names = {"a.ta", "b.ta", "prop.ta", "robot.ta"};
        pipeline.write_source("set/a.ta", "a");
        pipeline.write_source("set/b.ta", "b");
        pipeline.write_source("set/prop.ta", "prop");
        pipeline.write_source("set/robot.ta", "sub Body\nrobot");
        pipeline.scan_and_import();
        const asset_id a = pipeline.id_of("set/a.ta");
        const asset_id b = pipeline.id_of("set/b.ta");
        pipeline.write_source("set/a.ta", "dep " + b.to_string() + "\na");
        pipeline.write_source("set/b.ta", "dep " + a.to_string() + "\nb");
        pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        REQUIRE(pipeline.database->status_of(a) == asset_record_status::CYCLIC_DEPENDENCY);
        REQUIRE(pipeline.database->status_of(b) == asset_record_status::CYCLIC_DEPENDENCY);
        const asset_id prop = pipeline.id_of("set/prop.ta");
        const asset_id robot = pipeline.id_of("set/robot.ta");
        const asset_id body = pipeline.id_of("set/robot.ta#Body");
        const usize records = pipeline.database->record_count();

        // The folder is renamed in a file manager: every file in it arrives in one update.
        for (const std::string_view name : names) {
            move_outside_editor(
              *pipeline.fileSystem,
              "assets/set/" + std::string(name),
              "assets/stage/" + std::string(name)
            );
        }
        CHECK(fixture.tick() == 0);
        // Nothing is imported: every cached file is what its source and settings give. (The two members of the
        // cycle used to be imported once more, only because the check had marked them before they were looked at.)
        CHECK(fixture.controller.last_report().sourcesReimported == 0);
        CHECK(pipeline.database->record_count() == records);
        const std::array<asset_id, 4> ids = {a, b, prop, robot};
        for (usize index = 0; index < names.size(); ++index) {
            CAPTURE(names[index]);
            const std::string moved = "assets://stage/" + std::string(names[index]);
            CHECK(pipeline.database->find_by_path(moved) == std::optional<asset_id>(ids[index]));
            CHECK(pipeline.database->asset_path_of(ids[index]) == std::optional<std::string>(moved));
            CHECK_FALSE(pipeline.database->find_by_path("assets://set/" + std::string(names[index])).has_value());
        }
        CHECK(pipeline.database->find_by_path("assets://stage/robot.ta#Body") == std::optional<asset_id>(body));
        CHECK_FALSE(pipeline.database->find_by_path("assets://set/robot.ta#Body").has_value());
        CHECK(pipeline.database->status_of(prop) == asset_record_status::OK);
        CHECK(pipeline.database->status_of(robot) == asset_record_status::OK);
        CHECK(pipeline.database->status_of(body) == asset_record_status::OK);

        // The two that depend on each other are members of a cycle still. The update checks for cycles once,
        // after every file of the folder has its record again.
        CHECK(pipeline.database->status_of(a) == asset_record_status::CYCLIC_DEPENDENCY);
        CHECK(pipeline.database->status_of(b) == asset_record_status::CYCLIC_DEPENDENCY);

        // What was not in the folder is where it was.
        CHECK(pipeline.database->find_by_path("assets://texture.ta") == std::optional<asset_id>(fixture.texture));
        CHECK(pipeline.database->status_of(fixture.texture) == asset_record_status::OK);
    }

    TEST_CASE("regression - code sweep F299 a copy refused before a scan is still taken up after it") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        pipeline_fixture &pipeline = fixture.pipeline;
        pipeline.write_source("prop.ta", "prop");
        pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id prop = pipeline.id_of("prop.ta");
        const usize records = pipeline.database->record_count();

        copy_outside_editor(*pipeline.fileSystem, "assets/prop.ta", "assets/kept/prop.ta");
        CHECK(fixture.tick() == 0);
        CHECK_FALSE(pipeline.database->find_by_path("assets://kept/prop.ta").has_value());

        // An export scans in the middle of the session, and the scan gives the copy a record that says it is
        // left out. That record is not the file's own, and must not stand in the copy's way later.
        CONJURE_REQUIRE_OK(pipeline.database->scan());
        const std::optional<asset_id> leftOut = pipeline.database->find_by_path("assets://kept/prop.ta");
        REQUIRE(leftOut.has_value());
        REQUIRE(pipeline.database->status_of(*leftOut) == asset_record_status::DUPLICATE_UUID);
        REQUIRE(pipeline.database->record_count() == records + 1);

        CONJURE_REQUIRE_OK(pipeline.fileSystem->remove("assets/prop.ta"));
        CONJURE_REQUIRE_OK(pipeline.fileSystem->remove("assets/prop.ta.meta"));
        fixture.tick();
        fixture.tick();
        CHECK(pipeline.database->find_by_path("assets://kept/prop.ta") == std::optional<asset_id>(prop));
        CHECK(pipeline.database->status_of(prop) == asset_record_status::OK);
        CHECK_FALSE(pipeline.database->find(*leftOut).has_value());
        CHECK(pipeline.database->record_count() == records);
        core::result<asset_handle> loaded = pipeline.manager->load_blocking(prop);
        CONJURE_REQUIRE_OK(loaded);
        CHECK(CONJURE_REQUIRE_NOT_NULL(loaded.value().get<test_asset>()).content == "prop");
    }

    TEST_CASE("hot_reload - the refusal of a copy says what to do, and doing it makes the copy an asset of its own") {
        reload_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        pipeline_fixture &pipeline = fixture.pipeline;
        pipeline.write_source("prop.ta", "prop");
        pipeline.scan_and_import();
        CONJURE_REQUIRE_OK(fixture.watcher.snapshot());
        const asset_id prop = pipeline.id_of("prop.ta");

        copy_outside_editor(*pipeline.fileSystem, "assets/prop.ta", "assets/kept/prop.ta");
        CHECK(fixture.tick() == 0);
        CHECK(logs.contains(core::log_level::WARN, "hot reload cannot add 'assets://kept/prop.ta'"));
        CHECK(logs.contains(core::log_level::WARN, "which assets://prop.ta has"));
        CHECK(logs.contains(core::log_level::WARN, "delete its .meta to make it an asset of its own"));
        CHECK(logs.count(core::log_level::WARN) == 1);

        // The user deletes the copy's meta. The copy is asked again a watcher pass later, gets a meta with a
        // uuid of its own and is imported; the original is as it was.
        CONJURE_REQUIRE_OK(pipeline.fileSystem->remove("assets/kept/prop.ta.meta"));
        fixture.tick();
        fixture.tick();
        const std::optional<asset_id> own = pipeline.database->find_by_path("assets://kept/prop.ta");
        REQUIRE(own.has_value());
        CHECK(*own != prop);
        CHECK(pipeline.database->status_of(*own) == asset_record_status::OK);
        CHECK(pipeline.database->find_by_path("assets://prop.ta") == std::optional<asset_id>(prop));
        CHECK(pipeline.database->status_of(prop) == asset_record_status::OK);
        CHECK(logs.count(core::log_level::WARN) == 1);
        core::result<asset_handle> loaded = pipeline.manager->load_blocking(*own);
        CONJURE_REQUIRE_OK(loaded);
        CHECK(CONJURE_REQUIRE_NOT_NULL(loaded.value().get<test_asset>()).content == "prop");
    }
}
