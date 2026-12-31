#include "conjure/testing/doctest.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/spin.h"
#include "assets_test_support.h"

#include "conjure/assets/asset_manager.h"
#include "conjure/assets/file_watcher.h"
#include "conjure/assets/hot_reload.h"

#include <array>
#include <atomic>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::assets;
using namespace conjure::assets::testing;

namespace {
    constexpr u32 MAX_POLLS = 60'000'000;
    constexpr asset_type_id OTHER_TYPE = asset_type_traits<other_asset>::id();
    constexpr asset_type_id COUNTED_TYPE = asset_type_traits<counted_asset>::id();

    class switching_importer final : public asset_importer {
        public:
            [[nodiscard]] std::string_view id() const noexcept override {
                return "conjure.test.switch";
            }
            [[nodiscard]] u32 version() const noexcept override {
                return 1;
            }
            [[nodiscard]] std::span<const std::string_view> extensions() const noexcept override {
                static constexpr std::array<std::string_view, 1> EXTENSIONS = {".switch"};
                return EXTENSIONS;
            }
            [[nodiscard]] core::result<import_output> import(import_context &context) const override {
                import_output output = {};
                imported_asset &item = output.assets.emplace_back();
                item.displayName = "item";
                item.type = text_of(context.source_bytes()) == "A" ? COUNTED_TYPE : OTHER_TYPE;
                item.payload.assign(context.source_bytes().begin(), context.source_bytes().end());
                return output;
            }
    };

    std::unique_ptr<memory_asset_source> source_with(std::vector<std::pair<asset_id, std::string>> blobs) {
        auto source = std::make_unique<memory_asset_source>();
        for (auto &[id, content] : blobs) {
            source->add(make_test_blob(id, content), "assets://" + content + ".ta");
        }
        return source;
    }
}

TEST_SUITE("assets/asset_manager") {

    TEST_CASE("regression - A9-2 re-import switches the held slot and retires its old type") {
        pipeline_fixture fixture = {};
        asset_manager &manager = *fixture.manager;
        CONJURE_REQUIRE_OK(fixture.importers.register_importer(std::make_unique<switching_importer>()));
        fixture.write_source("item.switch", "A");
        fixture.scan_and_import();
        const asset_id id = fixture.id_of("item.switch");
        const asset_handle held = manager.load(id);
        manager.flush();
        const auto old = held.ref<counted_asset>();
        const counted_asset &original = CONJURE_REQUIRE_NOT_NULL(old.get());
        const asset_ref<other_asset> next(id, manager.bind_slot(id));
        std::vector<asset_event> events = {};
        const auto subscription = manager.subscribe([&events](const asset_event &event) {
            events.push_back(event);
            events.back().error = nullptr;
        });
        polling_file_watcher watcher(*fixture.fileSystem, fixture.jobs, 0.0);
        hot_reload_controller controller(*fixture.database, manager, watcher, fixture.jobs);
        watcher.add_root("assets");
        CONJURE_REQUIRE_OK(watcher.snapshot());

        SUBCASE("explicit re-import") {
            fixture.write_source("item.switch", "B1");
            fixture.scan_and_import();
            manager.reload(id);
        }
        SUBCASE("watcher supersedes a queued reload before deferral") {
            manager.reload(id);
            fixture.write_source("item.switch", "B1");
            CONJURE_REQUIRE_OK(watcher.scan_now());
            CONJURE_REQUIRE_OK(watcher.scan_now());
            controller.update();
            CHECK(controller.deferred_count() == 0);
            CHECK(controller.reloads_this_frame() == 1);
        }
        CHECK(old.get() == nullptr);
        CHECK(next.get() == nullptr);
        CHECK(held.state() == asset_state::QUEUED);
        CHECK(manager.load(id) == held);
        manager.flush();
        CHECK(old.get() == nullptr);
        CHECK(manager.stats().slots == 1);
        REQUIRE(held.type() == OTHER_TYPE);
        CHECK(manager.bind<other_asset>(id).slot() == old.slot());
        CHECK(CONJURE_REQUIRE_NOT_NULL(next.get()).content == "B1");
        REQUIRE(events.size() == 2);
        CHECK(events[0].kind == asset_event_kind::UNLOADED);
        CHECK(events[0].type == COUNTED_TYPE);
        CHECK(events[1].kind == asset_event_kind::LOADED);
        CHECK(events[1].type == OTHER_TYPE);
        manager.begin_frame(RETIRE_FRAMES - 1);
        manager.update();
        REQUIRE(controls().liveCountedAssets.load() == 1);
        CHECK(original.content == "A");
        manager.end_frame();
        manager.begin_frame(RETIRE_FRAMES);
        manager.update();
        CHECK(controls().liveCountedAssets.load() == 0);
        manager.end_frame();

        const other_asset *same = next.get();
        fixture.write_source("item.switch", "B updated");
        fixture.scan_and_import();
        manager.reload(id);
        CHECK(next.get() == same);
        CHECK(held.state() == asset_state::RELOADING);
        manager.flush();
        CHECK(CONJURE_REQUIRE_NOT_NULL(next.get()).content == "B updated");
        CHECK(events.back().kind == asset_event_kind::RELOADED);
        fixture.write_source("item.switch", "A");
        fixture.scan_and_import();
        manager.reload(id);
        manager.flush();
        CHECK(next.get() == nullptr);
        CHECK(CONJURE_REQUIRE_NOT_NULL(old.get()).content == "A");
        CHECK(held.slot() == old.slot());
        manager.unsubscribe(subscription);
    }

    TEST_CASE("regression - A9-2 re-type leaves the finalise list and rejoins once in priority and FIFO order") {
        pipeline_fixture fixture = {};
        asset_manager_desc desc = {};
        desc.jobs = &fixture.jobs;
        desc.finaliseBudgetSeconds = 0.0;
        auto source = std::make_unique<memory_asset_source>();
        memory_asset_source &blobs = *source;
        for (u64 index = 1; index <= 6; ++index) {
            blobs.add(make_test_blob(test_id(index), "old"));
        }
        desc.source = std::move(source);
        asset_manager manager(std::move(desc));
        register_test_types(manager.types());
        const asset_handle held = manager.load(test_id(2));
        bool reloading = false;
        SUBCASE("first stage") {
            REQUIRE(held.state() == asset_state::QUEUED);
        }
        SUBCASE("reload waiting to finalise") {
            reloading = true;
            manager.flush();
            manager.reload(held.id());
        }
        SUBCASE("a queued switch keeps its place ahead of a peer") {
            const asset_handle peer = manager.load(test_id(3));
            blobs.add(make_test_blob(held.id(), "new", {}, OTHER_TYPE));
            manager.reload(held.id());
            CHECK(held.type() == OTHER_TYPE);
            manager.update();
            CHECK(held.state() == asset_state::LOADED);
            CHECK(peer.state() == asset_state::FINALISING);
            return;
        }
        const asset_handle first = manager.load(test_id(1), asset_load_priority::HIGH);
        const asset_handle peer = manager.load(test_id(3));
        const asset_handle low = manager.load(test_id(4), asset_load_priority::LOW);
        manager.update();
        REQUIRE(first.state() == asset_state::LOADED);
        REQUIRE(held.state() == (reloading ? asset_state::RELOADING : asset_state::FINALISING));
        REQUIRE(controls().loadCpuCalls == (reloading ? 5 : 4));
        blobs.add(make_test_blob(held.id(), "replacement", {}, OTHER_TYPE));
        manager.reload(held.id());
        CHECK(held.state() == asset_state::QUEUED);
        CHECK(held.get<test_asset>() == nullptr);
        const asset_handle late = manager.load(test_id(5));
        const asset_handle high = manager.load(test_id(6), asset_load_priority::HIGH);
        std::vector<asset_id> order = {};
        const auto subscription = manager.subscribe([&order](const asset_event &event) {
            if (event.kind != asset_event_kind::UNLOADED) {
                order.push_back(event.id);
            }
        });
        for (const asset_handle *expected : {&high, &peer, &held, &late, &low}) {
            const usize size = order.size();
            CAPTURE(size);
            manager.update();
            REQUIRE(order.size() == size + 1);
            CHECK(order.back() == expected->id());
        }
        CHECK(held.type() == OTHER_TYPE);
        CHECK(held.version() == (reloading ? 3 : 1));
        CHECK(controls().finaliseCalls == (reloading ? 6 : 5));
        CHECK(manager.stats().pending == 0);
        manager.unsubscribe(subscription);
    }

    TEST_CASE("regression - A9-2 a change between queue and read retries the confirmed type [parallel]") {
        parking_controls parking = {};
        pipeline_fixture fixture(1);
        park_release release(parking);
        asset_manager &manager = *fixture.manager;
        const asset_id id = test_id(1);
        auto source = std::make_unique<parking_source>(parking, park_point::CONTAINS);
        memory_asset_source &blobs = source->inner();
        manager.swap_source(std::move(source));
        blobs.add(make_test_blob(id, "first"));
        const asset_handle held = manager.load(id);
        SUBCASE("job before read") {
            parking.park = true;
            manager.update();
            REQUIRE(conjure::testing::spin_until_polls([&] { return parking.callsInProgress.load() != 0; }, MAX_POLLS));
            blobs.add(make_test_blob(id, "second", {}, OTHER_TYPE));
            parking.park = false;
            manager.flush();
        }
        SUBCASE("blocking takeover before dispatch") {
            blobs.add(make_test_blob(id, "second", {}, OTHER_TYPE));
            CONJURE_REQUIRE_OK(manager.load_blocking(id));
        }
        REQUIRE(held.type() == OTHER_TYPE);
        CHECK(CONJURE_REQUIRE_NOT_NULL(held.get<other_asset>()).content == "second");
        CHECK(manager.stats().jobsInFlight == 0);
    }

    TEST_CASE("regression - A9-2 a provisional bind cannot redirect an untyped worker's output [parallel]") {
        parking_controls parking = {};
        pipeline_fixture fixture(1);
        park_release release(parking);
        asset_manager &manager = *fixture.manager;
        const asset_id id = test_id(1);
        auto source = std::make_unique<parking_source>(parking, park_point::CONTAINS);
        memory_asset_source &blobs = source->inner();
        manager.swap_source(std::move(source));
        const asset_handle held = manager.load(id);
        parking.park = true;
        manager.update();
        REQUIRE(conjure::testing::spin_until_polls([&] { return parking.callsInProgress.load() != 0; }, MAX_POLLS));
        REQUIRE(manager.bind<other_asset>(id).is_bound());
        // Keep a stale stage from finalising so even the old code stops before an unsafe cast.
        blobs.add(make_test_blob(id, "actual", {test_id(2)}));
        CHECK(manager.types().is_in_use(asset_type_traits<test_asset>::id()));
        CHECK_FALSE(manager.types().is_in_use(COUNTED_TYPE));
        parking.park = false;
        fixture.jobs.wait_idle();
        manager.update();
        CHECK(held.state() == asset_state::FAILED);
        CHECK(manager.find_slot(test_id(2)) == nullptr);
        CHECK(CONJURE_REQUIRE_NOT_NULL(manager.last_error(id)).is(assets_error::TYPE_MISMATCH));
    }

    TEST_CASE("regression - A9-2 re-type during a reload discards stale work while a held reader runs [parallel]") {
        pipeline_fixture fixture(3);
        asset_manager &manager = *fixture.manager;
        const asset_id id = test_id(1);
        auto source = source_with({{id, "first"}});
        memory_asset_source &blobs = *source;
        manager.swap_source(std::move(source));
        const asset_handle held = manager.load(id);
        manager.flush();
        const auto ref = held.ref<test_asset>();
        const asset_ref<other_asset> next(id, ref.slot());
        REQUIRE(next.get() == nullptr);
        REQUIRE(ref.get() != nullptr);
        controls().blockLoadCpu = true;
        manager.reload(id);
        manager.update();
        REQUIRE(conjure::testing::spin_until_polls([] { return controls().loadCpuCalls.load() == 2; }, MAX_POLLS));
        std::atomic<u32> reading = 0;
        std::atomic<bool> stop = false;
        std::atomic<bool> valid = true;
        const auto read = [&](const auto &reference, std::string_view expected) {
            ++reading;
            while (!stop.load()) {
                const auto *value = reference.get();
                if (value != nullptr && value->content != expected) {
                    valid = false;
                }
            }
        };
        const auto a = fixture.jobs.schedule([&] { read(ref, "first"); }, core::jobs::job_priority::LOW);
        const auto b = fixture.jobs.schedule([&] { read(next, "replacement"); }, core::jobs::job_priority::LOW);
        const bool started = conjure::testing::spin_until_polls([&] { return reading.load() == 2; }, MAX_POLLS);
        blobs.add(make_test_blob(id, "replacement", {}, OTHER_TYPE));
        manager.reload(id);
        CHECK(ref.get() == nullptr);
        CHECK(held.state() == asset_state::LOADING);
        CHECK(manager.types().is_in_use(asset_type_traits<test_asset>::id()));
        controls().blockLoadCpu = false;
        manager.flush();
        const u32 finalised = controls().finaliseCalls.load();
        // No frame advance or unregister until the readers stop. D4 keeps every observed payload alive.
        constexpr u32 SWITCHES = 65'536;
        for (u32 index = 0; index < SWITCHES; ++index) {
            const bool old = index % 2 == 0;
            blobs.add(old ? make_test_blob(id, "first") : make_test_blob(id, "replacement", {}, OTHER_TYPE));
            manager.reload(id);
            const bool loaded = manager.load_blocking(id).has_value();
            if (!loaded || (ref.get() != nullptr) != old || (next.get() != nullptr) == old) {
                valid = false;
            }
        }
        stop.store(true);
        fixture.jobs.wait(a);
        fixture.jobs.wait(b);
        CHECK(started);
        CHECK(valid.load());
        CHECK(ref.get() == nullptr);
        CHECK(finalised == 1);
        CHECK(manager.stats().jobsInFlight == 0);
        CHECK_FALSE(manager.types().is_in_use(asset_type_traits<test_asset>::id()));
        REQUIRE(held.type() == OTHER_TYPE);
        CHECK(CONJURE_REQUIRE_NOT_NULL(held.get<other_asset>()).content == "replacement");
    }

    TEST_CASE("asset_manager - shutdown cancellation spares held and pinned loads") {
        pipeline_fixture fixture = {};
        asset_manager &manager = *fixture.manager;
        manager.swap_source(source_with({
            {test_id(1), "first"}, {test_id(2), "second"}, {test_id(3), "held"}, {test_id(4), "pinned"}
        }));
        (void) manager.load(test_id(1));
        (void) manager.load(test_id(2));
        const auto held = manager.load(test_id(3));
        (void) manager.load(test_id(4));
        manager.pin(test_id(4), true);
        REQUIRE(manager.cancel_unused_loads());
        CHECK_FALSE(manager.cancel_unused_loads());
        manager.flush();
        CHECK(manager.state_of(test_id(1)) == asset_state::UNLOADED);
        CHECK(manager.state_of(test_id(2)) == asset_state::UNLOADED);
        CHECK(held.state() == asset_state::LOADED);
        CHECK(manager.state_of(test_id(4)) == asset_state::LOADED);
        manager.pin(test_id(4), false);
    }

    TEST_CASE("regression - A9-2 a pending type stays registered until cancellation or shutdown drains [parallel]") {
        pipeline_fixture fixture(1);
        asset_manager &manager = *fixture.manager;
        const asset_id id = test_id(1);
        auto source = source_with({{id, "first"}});
        memory_asset_source &blobs = *source;
        manager.swap_source(std::move(source));
        static_cast<void>(manager.load(id));
        controls().blockLoadCpu = true;
        manager.update();
        REQUIRE(conjure::testing::spin_until_polls([] { return controls().loadCpuCalls.load() == 1; }, MAX_POLLS));
        blobs.add(make_test_blob(id, "replacement", {}, OTHER_TYPE));
        manager.reload(id);
        CHECK(manager.types().is_in_use(OTHER_TYPE));
        CONJURE_CHECK_ERROR(manager.types().unregister_type(OTHER_TYPE), core::error_code::INVALID_STATE);
        controls().blockLoadCpu = false;
        SUBCASE("cancel without a hold") {
            CHECK(manager.cancel_load(id));
            manager.flush();
        }
        SUBCASE("shutdown") {
            manager.shutdown();
        }
        CHECK(manager.type_of(id) == OTHER_TYPE);
        CHECK(manager.state_of(id) == asset_state::UNLOADED);
        CHECK(manager.stats().jobsInFlight == 0);
        CHECK_FALSE(manager.types().is_in_use(OTHER_TYPE));
    }

    TEST_CASE("regression - A9-2 an initially unknown job protects its decoder across a source change [parallel]") {
        pipeline_fixture fixture(1);
        asset_manager &manager = *fixture.manager;
        auto source = std::make_unique<memory_asset_source>();
        memory_asset_source &blobs = *source;
        manager.swap_source(std::move(source));
        const asset_handle held = manager.load(test_id(1));
        REQUIRE(held.type() == asset_type_id::INVALID);
        blobs.add(make_test_blob(held.id(), "old"));
        controls().blockLoadCpu = true;
        manager.update();
        REQUIRE(conjure::testing::spin_until_polls([] { return controls().loadCpuCalls.load() == 1; }, MAX_POLLS));
        SUBCASE("learning the running decoder's type keeps its work") {
            manager.reload(held.id());
            controls().blockLoadCpu = false;
            manager.flush();
            CHECK(controls().loadCpuCalls == 1);
            CHECK(held.state() == asset_state::LOADED);
        }
        SUBCASE("a different type supersedes the job") {
            blobs.add(make_test_blob(held.id(), "new", {}, OTHER_TYPE));
            manager.reload(held.id());
            CHECK(manager.types().is_in_use(asset_type_traits<test_asset>::id()));
            CHECK(manager.types().is_in_use(OTHER_TYPE));
            CHECK_FALSE(manager.types().is_in_use(COUNTED_TYPE));
            controls().blockLoadCpu = false;
            fixture.jobs.wait_idle();
            CHECK(manager.types().is_in_use(asset_type_traits<test_asset>::id()));
            manager.flush();
            CHECK_FALSE(manager.types().is_in_use(asset_type_traits<test_asset>::id()));
            CHECK(held.type() == OTHER_TYPE);
            CHECK(held.state() == asset_state::LOADED);
            CHECK(controls().finaliseCalls == 0);
        }
    }

    TEST_CASE("regression - A9-2 a changed dependency closing a blocking reload cycle preserves the parent") {
        pipeline_fixture fixture = {};
        asset_manager &manager = *fixture.manager;
        auto source = source_with({{test_id(1), "root"}, {test_id(2), "old"}});
        memory_asset_source &blobs = *source;
        manager.swap_source(std::move(source));
        const asset_handle root = manager.load(test_id(1));
        manager.flush();
        const test_asset *original = root.get<test_asset>();
        REQUIRE(original != nullptr);
        REQUIRE(manager.bind<test_asset>(test_id(2)).is_bound());
        SUBCASE("same type") {
            blobs.add(make_test_blob(test_id(2), "new", {root.id()}));
        }
        SUBCASE("changed type") {
            blobs.add(make_test_blob(test_id(2), "new", {root.id()}, OTHER_TYPE));
        }
        blobs.add(make_test_blob(root.id(), "reload", {test_id(2)}));
        manager.reload(root.id());
        CONJURE_CHECK_ERROR(manager.load_blocking(root.id()), assets_error::CYCLIC_DEPENDENCY);
        CHECK(root.state() == asset_state::LOADED);
        CHECK(root.get<test_asset>() == original);
        CHECK(CONJURE_REQUIRE_NOT_NULL(manager.last_error(root.id())).is(assets_error::CYCLIC_DEPENDENCY));
    }

    TEST_CASE("regression - A9-2 a blocking first load stops before visiting a sibling after a cycle") {
        pipeline_fixture fixture = {};
        asset_manager &manager = *fixture.manager;
        auto source = std::make_unique<memory_asset_source>();
        source->add(make_test_blob(test_id(1), "X", {test_id(2), test_id(3)}));
        source->add(make_test_blob(test_id(2), "A", {test_id(1)}));
        source->add(make_test_blob(test_id(3), "B", {test_id(1)}));
        manager.swap_source(std::move(source));
        CONJURE_CHECK_ERROR(manager.load_blocking(test_id(1)), assets_error::CYCLIC_DEPENDENCY);
        CHECK(manager.state_of(test_id(2)) == asset_state::FAILED);
        CHECK(manager.state_of(test_id(3)) == asset_state::QUEUED);
        // As in the async pipeline, B can load with X's fallback after X fails.
        manager.flush();
        CHECK(manager.state_of(test_id(3)) == asset_state::LOADED);
    }

    TEST_CASE("regression - A9-2 a repeated watcher change defers while the new type is pending [parallel]") {
        pipeline_fixture fixture(2);
        asset_manager &manager = *fixture.manager;
        CONJURE_REQUIRE_OK(fixture.importers.register_importer(std::make_unique<switching_importer>()));
        fixture.write_source("item.ta", "first");
        fixture.scan_and_import();
        const asset_id id = fixture.id_of("item.ta");
        const asset_handle held = manager.load(id);
        controls().blockLoadCpu = true;
        manager.update();
        REQUIRE(conjure::testing::spin_until_polls([] { return controls().loadCpuCalls.load() == 1; }, MAX_POLLS));
        polling_file_watcher watcher(*fixture.fileSystem, fixture.jobs, 0.0);
        hot_reload_controller controller(*fixture.database, manager, watcher, fixture.jobs);
        watcher.add_root("assets");
        CONJURE_REQUIRE_OK(watcher.snapshot());
        const auto scan = [&]() {
            CONJURE_REQUIRE_OK(watcher.scan_now());
            CONJURE_REQUIRE_OK(watcher.scan_now());
            controller.update();
        };
        CONJURE_REQUIRE_OK(fixture.database->set_importer(id, "conjure.test.switch"));
        scan();
        REQUIRE(controller.reloads_this_frame() == 1);
        REQUIRE(controller.deferred_count() == 0);
        fixture.write_source("item.ta", "second");
        scan();
        CHECK(controller.reloads_this_frame() == 0);
        CHECK(controller.deferred_count() == 1);
        controls().blockLoadCpu = false;
        manager.flush();
        CHECK(CONJURE_REQUIRE_NOT_NULL(held.get<other_asset>()).content == "second");
    }

    TEST_CASE("regression - A9-2 reload learns an untyped asset after its first lookup misses [parallel]") {
        parking_controls parking = {};
        pipeline_fixture fixture(1);
        park_release release(parking);
        asset_manager &manager = *fixture.manager;
        auto source = std::make_unique<memory_asset_source>();
        memory_asset_source &blobs = *source;
        manager.swap_source(std::move(source));
        manager.add_source(std::make_unique<parking_source>(parking, park_point::CONTAINS));
        const asset_handle held = manager.load(test_id(1));
        REQUIRE(held.type() == asset_type_id::INVALID);
        SUBCASE("reload after the miss drains") {
            conjure::testing::log_capture logs = {};
            logs.allow_errors();
            manager.flush();
            REQUIRE(held.state() == asset_state::FAILED);
            REQUIRE(CONJURE_REQUIRE_NOT_NULL(manager.last_error(held.id())).is(assets_error::NOT_FOUND));
            blobs.add(make_test_blob(held.id(), "found", {}, OTHER_TYPE));
            manager.reload(held.id());
            CHECK(held.state() == asset_state::QUEUED);
        }
        SUBCASE("the primary missed and the empty secondary holds back NOT_FOUND") {
            parking.park = true;
            manager.update();
            REQUIRE(conjure::testing::spin_until_polls([&] { return parking.callsInProgress.load() != 0; }, MAX_POLLS));
            blobs.add(make_test_blob(held.id(), "found", {}, OTHER_TYPE));
            manager.reload(held.id());
            CHECK(held.type() == OTHER_TYPE);
            parking.park = false;
        }
        manager.flush();
        CHECK(held.state() == asset_state::LOADED);
        CHECK(manager.last_error(held.id()) == nullptr);
        CHECK(CONJURE_REQUIRE_NOT_NULL(held.get<other_asset>()).content == "found");
    }

    TEST_CASE("regression - A9-2 unloaded and failed slots refresh the recorded type on request") {
        pipeline_fixture fixture = {};
        asset_manager &manager = *fixture.manager;
        const asset_id id = test_id(1);
        auto source = source_with({{id, "first"}});
        memory_asset_source &blobs = *source;
        manager.swap_source(std::move(source));
        const asset_handle held = manager.make_handle(id);
        SUBCASE("unloaded") {
            blobs.add(make_test_blob(id, "new", {}, OTHER_TYPE));
            CHECK(manager.load(id) == held);
        }
        SUBCASE("failed") {
            controls().failLoadCpu = true;
            CHECK(manager.load(id) == held);
            manager.flush();
            REQUIRE(held.state() == asset_state::FAILED);
            controls().failLoadCpu = false;
            blobs.add(make_test_blob(id, "new", {}, OTHER_TYPE));
            manager.retry_failed(id);
        }
        CHECK(held.type() == OTHER_TYPE);
        CHECK(manager.last_error(id) == nullptr);
        manager.flush();
        CHECK(held.state() == asset_state::LOADED);
    }

    TEST_CASE("asset_manager - construction with an inline job system is cheap and empty") {
        pipeline_fixture fixture = {};
        const asset_manager_stats stats = fixture.manager->stats();
        CHECK(stats.slots == 0);
        CHECK(stats.loaded == 0);
        CHECK(stats.pending == 0);
        CHECK(stats.failed == 0);
        CHECK(stats.retired == 0);
        CHECK(stats.jobsInFlight == 0);
        CHECK(stats.bytesResident == 0);
        CHECK_FALSE(fixture.manager->is_shut_down());
        CHECK(fixture.manager->frame_index() == 0);
        CHECK(fixture.manager->types().size() == 3);
    }

    TEST_CASE("asset_manager_desc - the timing settings default to 2 ms of finalising and a 30 s blocking wait") {
        const asset_manager_desc desc = {};
        CHECK(desc.finaliseBudgetSeconds == 0.002);
        CHECK(desc.blockingTimeoutSeconds == 30.0);
        CHECK(desc.maxJobsInFlight == DEFAULT_MAX_JOBS_IN_FLIGHT);
        CHECK(desc.jobs == nullptr);
        CHECK(desc.source == nullptr);
    }

    TEST_CASE("asset_manager - bind creates a slot, never loads and agrees with bind_slot and make_handle") {
        pipeline_fixture fixture = {};
        fixture.manager->swap_source(source_with({{test_id(1), "one"}}));
        const asset_ref<test_asset> ref = fixture.manager->bind<test_asset>(test_id(1));
        CHECK(ref.is_bound());
        CHECK(ref.get() == nullptr);
        CHECK(ref.state() == asset_state::UNLOADED);
        CHECK(fixture.manager->state_of(test_id(1)) == asset_state::UNLOADED);
        CHECK(fixture.manager->stats().slots == 1);
        CHECK(fixture.manager->stats().pending == 0);

        CHECK(fixture.manager->bind_slot(test_id(1)) == ref.slot());
        CHECK(fixture.manager->bind_slot(test_id(1))->type.load() == asset_type_traits<test_asset>::id());
        const asset_handle handle = fixture.manager->make_handle(test_id(1));
        CHECK(handle.slot() == ref.slot());
        CHECK(handle.state() == asset_state::UNLOADED);
        CHECK(fixture.manager->stats().slots == 1);

        // The null uuid never gets a slot.
        CHECK_FALSE(fixture.manager->bind<test_asset>(asset_id()).is_bound());
        CHECK(fixture.manager->bind_slot(asset_id()) == nullptr);
        CHECK_FALSE(fixture.manager->make_handle(asset_id()).is_bound());
        CHECK_FALSE(fixture.manager->load(asset_id()).is_bound());
    }

    TEST_CASE("asset_manager - find_slot and type_of answer without creating a slot") {
        pipeline_fixture fixture = {};
        fixture.manager->swap_source(source_with({{test_id(1), "one"}}));
        CHECK(fixture.manager->find_slot(test_id(1)) == nullptr);
        CHECK(fixture.manager->find_slot(test_id(9)) == nullptr);
        CHECK(fixture.manager->find_slot(asset_id()) == nullptr);
        // The sources answer the type of a uuid nothing bound yet; an unknown uuid has none.
        REQUIRE(fixture.manager->type_of(test_id(1)).has_value());
        CHECK(fixture.manager->type_of(test_id(1)).value() == asset_type_traits<test_asset>::id());
        CHECK_FALSE(fixture.manager->type_of(test_id(9)).has_value());
        CHECK_FALSE(fixture.manager->type_of(asset_id()).has_value());
        CHECK(fixture.manager->stats().slots == 0);
        // Once bound, find_slot is the slot bind_slot returns and type_of reads the recorded type.
        const asset_slot *bound = fixture.manager->bind_slot(test_id(1));
        REQUIRE(bound != nullptr);
        CHECK(fixture.manager->find_slot(test_id(1)) == bound);
        CHECK(fixture.manager->type_of(test_id(1)).value() == asset_type_traits<test_asset>::id());
        // A slot bound for a uuid no source knows records no type, and type_of says so.
        const asset_slot *orphan = fixture.manager->bind_slot(test_id(9));
        REQUIRE(orphan != nullptr);
        CHECK(fixture.manager->find_slot(test_id(9)) == orphan);
        CHECK_FALSE(fixture.manager->type_of(test_id(9)).has_value());
        CHECK(fixture.manager->stats().slots == 2);
    }

    TEST_CASE("asset_manager - bind takes the type from the source and reports a mismatch once") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        fixture.manager->swap_source(source_with({{test_id(1), "one"}}));

        const asset_ref<other_asset> wrong = fixture.manager->bind<other_asset>(test_id(1));
        CHECK_FALSE(wrong.is_bound());
        CHECK(wrong.id() == test_id(1));
        CHECK(logs.count(core::log_level::ERR) == 1);
        static_cast<void>(fixture.manager->bind<other_asset>(test_id(1)));
        CHECK(logs.count(core::log_level::ERR) == 1);
        CHECK(fixture.manager->bind<test_asset>(test_id(1)).is_bound());

        // An unknown uuid takes the type from the first typed bind; another type then mismatches.
        const asset_ref<other_asset> fresh = fixture.manager->bind<other_asset>(test_id(2));
        CHECK(fresh.is_bound());
        CHECK_FALSE(fixture.manager->bind<test_asset>(test_id(2)).is_bound());
        CHECK(logs.count(core::log_level::ERR) == 2);
        const asset_handle handle = fixture.manager->make_handle(test_id(2));
        CHECK(handle.type() == asset_type_traits<other_asset>::id());
    }

    TEST_CASE("asset_manager - find resolves paths through the sources") {
        pipeline_fixture fixture = {};
        fixture.manager->swap_source(source_with({{test_id(1), "one"}, {test_id(2), "two"}}));
        CHECK(fixture.manager->find("assets://one.ta") == test_id(1));
        CHECK(fixture.manager->find("assets://two.ta") == test_id(2));
        CHECK_FALSE(fixture.manager->find("assets://three.ta").has_value());
    }

    TEST_CASE("asset_manager - fallback is created lazily, once, pinned, and get_or_fallback uses it") {
        pipeline_fixture fixture = {};
        fixture.manager->swap_source(source_with({{test_id(1), "one"}}));
        test_asset *fallback = fixture.manager->fallback<test_asset>();
        REQUIRE(fallback != nullptr);
        CHECK(fallback->content == "fallback");
        CHECK(fixture.manager->fallback<test_asset>() == fallback);
        CHECK(fixture.manager->fallback<other_asset>() == nullptr);
        CHECK(fixture.manager->fallback<other_asset>() == nullptr);

        const asset_ref<test_asset> ref = fixture.manager->bind<test_asset>(test_id(1));
        CHECK(fixture.manager->get_or_fallback(ref) == fallback);
        asset_handle handle = fixture.manager->load(test_id(1));
        settle(*fixture.manager);
        CHECK(fixture.manager->get_or_fallback(ref) == ref.get());
        CHECK(fixture.manager->get_or_fallback(ref)->content == "one");

        const asset_ref<test_asset> unbound = {};
        CHECK(fixture.manager->get_or_fallback(unbound) == fallback);
        CHECK(fixture.manager->collect() == 0);   // the fallback is not a slot and the handle is live
    }

    TEST_CASE("asset_manager - a PINNED_FALLBACK type gets its fallback at registration") {
        pipeline_fixture fixture = {};
        asset_type_desc desc = {};
        desc.id = make_asset_type_id("conjure.test.pinned");
        desc.name = "conjure.test.pinned";
        desc.flags = asset_type_flags::PINNED_FALLBACK;
        desc.loader = nullptr;
        CONJURE_REQUIRE_OK(fixture.manager->types().register_type(std::move(desc)));
        // Without a loader there is nothing to create; the registration itself must not fail.
        CHECK(fixture.manager->types().find("conjure.test.pinned") != nullptr);

        // test_asset re-registered with the flag creates its fallback eagerly.
        CONJURE_REQUIRE_OK(fixture.manager->types().unregister_type(asset_type_traits<test_asset>::id()));
        CONJURE_REQUIRE_OK(fixture.manager->types().register_type(
          make_asset_type_desc<test_asset>(std::make_unique<test_loader>(), 1, asset_type_flags::PINNED_FALLBACK)
        ));
        CHECK(fixture.manager->fallback<test_asset>() != nullptr);
        CONJURE_REQUIRE_OK(fixture.manager->types().unregister_type(asset_type_traits<test_asset>::id()));
        CHECK(fixture.manager->fallback<test_asset>() == nullptr);
    }

    TEST_CASE("regression - code sweep A9-1 unregistering a type frees its retired payloads first") {
        // A retired payload's deleter is code of the module that registered its type; the module may close its
        // binary right after the unregister, so the payloads cannot wait for RETIRE_FRAMES or ~asset_manager.
        pipeline_fixture fixture = {};
        controls().liveCountedAssets = 0;
        auto source = std::make_unique<memory_asset_source>();
        source->add(make_test_blob(test_id(1), "counted", {}, asset_type_traits<counted_asset>::id()));
        source->add(make_test_blob(test_id(2), "plain"));
        fixture.manager->swap_source(std::move(source));
        {
            const asset_handle counted = fixture.manager->load(test_id(1));
            const asset_handle plain = fixture.manager->load(test_id(2));
            settle(*fixture.manager);
            REQUIRE(counted.state() == asset_state::LOADED);
            REQUIRE(plain.state() == asset_state::LOADED);
        }
        CHECK(fixture.manager->collect() == 2);
        CHECK(fixture.manager->stats().retired == 2);
        CHECK(controls().liveCountedAssets.load() == 1);

        // Retired payloads do not keep a type in use: unloaded assets never block an unregister.
        CHECK_FALSE(fixture.manager->types().is_in_use(asset_type_traits<counted_asset>::id()));
        CONJURE_REQUIRE_OK(fixture.manager->types().unregister_type(asset_type_traits<counted_asset>::id()));
        CHECK(controls().liveCountedAssets.load() == 0);
        // Only the payloads of that type went; the other one keeps its frames.
        CHECK(fixture.manager->stats().retired == 1);
        fixture.manager->begin_frame(fixture.manager->frame_index() + RETIRE_FRAMES);
        fixture.manager->update();
        fixture.manager->end_frame();
        CHECK(fixture.manager->stats().retired == 0);
    }

    TEST_CASE("asset_manager - pin protects a slot from collect") {
        pipeline_fixture fixture = {};
        fixture.manager->swap_source(source_with({{test_id(1), "one"}}));
        CHECK_FALSE(fixture.manager->is_pinned(test_id(1)));
        fixture.manager->pin(test_id(1), true);
        CHECK(fixture.manager->is_pinned(test_id(1)));
        {
            asset_handle handle = fixture.manager->load(test_id(1));
            settle(*fixture.manager);
        }
        CHECK(fixture.manager->collect() == 0);
        CHECK(fixture.manager->state_of(test_id(1)) == asset_state::LOADED);
        fixture.manager->pin(test_id(1), false);
        CHECK(fixture.manager->collect() == 1);
        CHECK(fixture.manager->state_of(test_id(1)) == asset_state::UNLOADED);
        CHECK_FALSE(fixture.manager->is_pinned(test_id(99)));
        fixture.manager->pin(asset_id(), true);
    }

    TEST_CASE("asset_manager - state_of and last_error for unknown and failed assets") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        fixture.manager->swap_source(source_with({}));
        CHECK(fixture.manager->state_of(test_id(1)) == asset_state::UNLOADED);
        CHECK(fixture.manager->last_error(test_id(1)) == nullptr);
        asset_handle handle = fixture.manager->load(test_id(1));
        settle(*fixture.manager);
        CHECK(fixture.manager->state_of(test_id(1)) == asset_state::FAILED);
        REQUIRE(fixture.manager->last_error(test_id(1)) != nullptr);
        CHECK(fixture.manager->last_error(test_id(1))->is(assets_error::NOT_FOUND));
        CHECK(fixture.manager->failed_ids(assets_error::NOT_FOUND) == std::vector<asset_id>{test_id(1)});
        CHECK(fixture.manager->failed_ids(assets_error::CACHE_MISS).empty());
        CHECK(fixture.manager->stats().failed == 1);
    }

    TEST_CASE("asset_manager - subscribe and unsubscribe control event delivery") {
        pipeline_fixture fixture = {};
        fixture.manager->swap_source(source_with({{test_id(1), "one"}, {test_id(2), "two"}}));
        std::vector<asset_event_kind> kinds = {};
        const asset_subscription subscription = fixture.manager->subscribe([&kinds](const asset_event &event) {
            kinds.push_back(event.kind);
        });
        CHECK(subscription.is_valid());
        CHECK_FALSE(fixture.manager->subscribe({}).is_valid());

        asset_handle one = fixture.manager->load(test_id(1));
        settle(*fixture.manager);
        REQUIRE(kinds.size() == 1);
        CHECK(kinds[0] == asset_event_kind::LOADED);

        fixture.manager->unsubscribe(subscription);
        asset_handle two = fixture.manager->load(test_id(2));
        settle(*fixture.manager);
        CHECK(kinds.size() == 1);
        fixture.manager->unsubscribe(subscription);   // idempotent
    }

    TEST_CASE("asset_manager - begin_frame, end_frame and the frame index") {
        pipeline_fixture fixture = {};
        fixture.manager->begin_frame(41);
        CHECK(fixture.manager->frame_index() == 41);
        CHECK(fixture.manager->stats().frameIndex == 41);
        fixture.manager->update();
        fixture.manager->end_frame();
        fixture.manager->begin_frame(42);
        CHECK(fixture.manager->frame_index() == 42);
        fixture.manager->end_frame();
    }

    TEST_CASE("asset_manager - shutdown refuses new work and is idempotent") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        fixture.manager->swap_source(source_with({{test_id(1), "one"}}));
        asset_handle loaded = fixture.manager->load(test_id(1));
        settle(*fixture.manager);
        fixture.manager->shutdown();
        CHECK(fixture.manager->is_shut_down());
        fixture.manager->shutdown();

        asset_handle late = fixture.manager->load(test_id(2));
        CHECK(late.state() == asset_state::FAILED);
        REQUIRE(fixture.manager->last_error(test_id(2)) != nullptr);
        CHECK(fixture.manager->last_error(test_id(2))->is(assets_error::SHUTTING_DOWN));
        CONJURE_CHECK_ERROR(fixture.manager->load_blocking(test_id(2)), assets_error::SHUTTING_DOWN);
        fixture.manager->reload(test_id(1));
        CHECK(loaded.state() == asset_state::LOADED);
        CHECK(loaded.get<test_asset>()->content == "one");
        fixture.manager->update();
        fixture.manager->flush();
    }

    TEST_CASE("asset_manager - failed_ids follows slots through retry, success and repeated failure") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        std::unique_ptr<memory_asset_source> owned = source_with({{test_id(2), "two"}});
        memory_asset_source *source = owned.get();
        fixture.manager->swap_source(std::move(owned));

        asset_handle one = fixture.manager->load(test_id(1));
        asset_handle two = fixture.manager->load(test_id(2));
        asset_handle three = fixture.manager->load(test_id(3));
        settle(*fixture.manager);
        const std::vector<asset_id> bothMissing = {test_id(1), test_id(3)};
        CHECK(fixture.manager->failed_ids(assets_error::NOT_FOUND) == bothMissing);

        // Failing again after a retry lists the slot once.
        fixture.manager->retry_failed(test_id(1));
        settle(*fixture.manager);
        CHECK(fixture.manager->failed_ids(assets_error::NOT_FOUND) == bothMissing);
        CHECK(fixture.manager->failed_ids(assets_error::NOT_FOUND) == bothMissing);

        // A slot that loads leaves the list; the others keep their slot order.
        source->add(make_test_blob(test_id(1), "one"));
        fixture.manager->retry_failed(test_id(1));
        settle(*fixture.manager);
        CHECK(one.state() == asset_state::LOADED);
        CHECK(fixture.manager->failed_ids(assets_error::NOT_FOUND) == std::vector<asset_id>{test_id(3)});
        CHECK(fixture.manager->failed_ids(assets_error::CACHE_MISS).empty());
        CHECK(fixture.manager->stats().failed == 1);
    }

    TEST_CASE("asset_manager - a fallback asked for before its type is registered is created after registration") {
        pipeline_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.manager->types().unregister_type(asset_type_traits<test_asset>::id()));
        CHECK(fixture.manager->fallback<test_asset>() == nullptr);
        CONJURE_REQUIRE_OK(
          fixture.manager->types().register_type(make_asset_type_desc<test_asset>(std::make_unique<test_loader>(), 1))
        );
        test_asset *fallback = fixture.manager->fallback<test_asset>();
        REQUIRE(fallback != nullptr);
        CHECK(fallback->content == "fallback");

        // A PINNED_FALLBACK type creates it at registration even after an early request.
        CONJURE_REQUIRE_OK(fixture.manager->types().unregister_type(asset_type_traits<test_asset>::id()));
        CHECK(fixture.manager->fallback<test_asset>() == nullptr);
        CONJURE_REQUIRE_OK(fixture.manager->types().register_type(
          make_asset_type_desc<test_asset>(std::make_unique<test_loader>(), 1, asset_type_flags::PINNED_FALLBACK)
        ));
        REQUIRE(fixture.manager->fallback<test_asset>() != nullptr);
        CHECK(fixture.manager->fallback<test_asset>()->content == "fallback");
    }

    TEST_CASE("asset_manager - a subscriber removed during event delivery receives no further events") {
        pipeline_fixture fixture = {};
        fixture.manager->swap_source(source_with({{test_id(1), "one"}, {test_id(2), "two"}}));
        asset_manager &manager = *fixture.manager;
        asset_subscription second = {};
        usize firstEvents = 0;
        usize secondEvents = 0;
        const asset_subscription first = manager.subscribe([&manager, &second, &firstEvents](const asset_event &) {
            ++firstEvents;
            if (firstEvents == 1) {
                manager.unsubscribe(second);
            }
        });
        second = manager.subscribe([&secondEvents](const asset_event &) {
            ++secondEvents;
        });

        asset_handle one = manager.load(test_id(1));
        asset_handle two = manager.load(test_id(2));
        settle(manager);
        CHECK(one.state() == asset_state::LOADED);
        CHECK(two.state() == asset_state::LOADED);
        CHECK(firstEvents == 2);
        CHECK(secondEvents == 0);
        manager.unsubscribe(first);
    }

    TEST_CASE("asset_manager - a type mismatch is logged again by a new asset_manager") {
        for (u32 round = 0; round < 2; ++round) {
            CAPTURE(round);
            pipeline_fixture fixture = {};
            conjure::testing::log_capture logs = {};
            logs.allow_errors();
            fixture.manager->swap_source(source_with({{test_id(77), "seventy-seven"}}));
            CHECK_FALSE(fixture.manager->bind<other_asset>(test_id(77)).is_bound());
            CHECK_FALSE(fixture.manager->bind<other_asset>(test_id(77)).is_bound());
            CHECK(logs.count(core::log_level::ERR) == 1);
        }
    }

    TEST_CASE("asset_load_batch - progress, completion and loaded count") {
        const asset_load_batch empty = {};
        CHECK(empty.is_complete());
        CHECK(empty.progress() == 1.0f);
        CHECK(empty.size() == 0);
        CHECK(empty.loaded_count() == 0);

        asset_slot loaded = {};
        loaded.state.store(asset_state::LOADED);
        asset_slot failed = {};
        failed.state.store(asset_state::FAILED);
        asset_slot pending = {};
        pending.state.store(asset_state::LOADING);
        std::vector<asset_handle> handles = {};
        handles.emplace_back(&loaded);
        handles.emplace_back(&failed);
        handles.emplace_back(&pending);
        handles.emplace_back();
        const asset_load_batch batch(std::move(handles));
        CHECK(batch.size() == 4);
        CHECK_FALSE(batch.is_complete());
        CHECK(batch.progress() == doctest::Approx(0.75f));
        CHECK(batch.loaded_count() == 1);
        CHECK(batch.handles().size() == 4);
        pending.state.store(asset_state::LOADED);
        CHECK(batch.is_complete());
        CHECK(batch.progress() == 1.0f);
        CHECK(batch.loaded_count() == 2);
    }

    TEST_CASE("regression - #268 a script caller's blocking load inside a frame is reported in C# words, once per "
              "frame, and a native caller keeps the C++ text") {
        pipeline_fixture fixture = {};
        fixture.manager->swap_source(source_with({{test_id(1), "one"}, {test_id(2), "two"}, {test_id(3), "three"}}));
        conjure::testing::log_capture logs = {};
        CONJURE_REQUIRE_OK(fixture.manager->load_blocking(test_id(1), blocking_load_warning::WARN_INSIDE_FRAME_SCRIPT));
        CHECK(logs.count(core::log_level::WARN) == 0);   // outside a frame: no hitch to report

        fixture.manager->begin_frame(1);
        CONJURE_REQUIRE_OK(fixture.manager->load_blocking(test_id(2), blocking_load_warning::WARN_INSIDE_FRAME_SCRIPT));
        CONJURE_REQUIRE_OK(fixture.manager->load_blocking(test_id(1), blocking_load_warning::WARN_INSIDE_FRAME_SCRIPT));
        CONJURE_REQUIRE_OK(fixture.manager->load_blocking(test_id(1)));
        fixture.manager->end_frame();
        std::vector<std::string> warnings = logs.messages(core::log_level::WARN);
        REQUIRE(warnings.size() == 1);
        CHECK(warnings[0].find("AssetRef.LoadBlocking()") != std::string::npos);
        CHECK(warnings[0].find("AssetRef.Load()") != std::string::npos);
        CHECK(warnings[0].find("load_blocking(") == std::string::npos);
        CHECK(warnings[0].find("load_batch") == std::string::npos);

        fixture.manager->begin_frame(2);
        CONJURE_REQUIRE_OK(fixture.manager->load_blocking(test_id(3)));
        fixture.manager->end_frame();
        warnings = logs.messages(core::log_level::WARN);
        REQUIRE(warnings.size() == 2);
        CHECK(warnings[1].find("load_blocking(") != std::string::npos);
        CHECK(warnings[1].find("load_batch()") != std::string::npos);
        CHECK(warnings[1].find("AssetRef") == std::string::npos);
    }

    // A wheel (1), a car that depends on it (2), a garage that depends on the car (3), and one beside them (4).
    TEST_CASE("asset_manager - what depends on a type it holds a copy of loads again when that publishes again") {
        const auto build = [](pipeline_fixture &fixture) -> memory_asset_source & {
            auto source = source_with({{test_id(1), "wheel"}, {test_id(4), "alone"}});
            memory_asset_source &blobs = *source;
            blobs.add(make_test_blob(test_id(2), "car", {test_id(1)}));
            blobs.add(make_test_blob(test_id(3), "garage", {test_id(2)}));
            fixture.manager->swap_source(std::move(source));
            return blobs;
        };
        SUBCASE("at every depth, and nothing beside it") {
            pipeline_fixture fixture(0, asset_type_flags::DEPENDENTS_HOLD_COPY);
            asset_manager &manager = *fixture.manager;
            memory_asset_source &blobs = build(fixture);
            const asset_handle garage = manager.load(test_id(3));
            const asset_handle alone = manager.load(test_id(4));
            manager.flush();
            const asset_handle wheel = manager.make_handle(test_id(1));
            const asset_handle car = manager.make_handle(test_id(2));
            REQUIRE(garage.state() == asset_state::LOADED);
            const u32 wheelBefore = wheel.version();
            const u32 carBefore = car.version();
            const u32 garageBefore = garage.version();
            const u32 aloneBefore = alone.version();

            blobs.add(make_test_blob(test_id(1), "wide"));
            manager.reload(test_id(1));
            manager.flush();
            CHECK(CONJURE_REQUIRE_NOT_NULL(wheel.get<test_asset>()).content == "wide");
            CHECK(wheel.version() == wheelBefore + 1);
            CHECK(car.version() == carBefore + 1);
            CHECK(garage.version() == garageBefore + 1);
            CHECK(alone.version() == aloneBefore);
            CHECK(garage.state() == asset_state::LOADED);
        }
        SUBCASE("not for a type without the flag") {
            pipeline_fixture fixture = {};
            asset_manager &manager = *fixture.manager;
            memory_asset_source &blobs = build(fixture);
            const asset_handle garage = manager.load(test_id(3));
            manager.flush();
            const asset_handle car = manager.make_handle(test_id(2));
            const u32 carBefore = car.version();
            const u32 garageBefore = garage.version();
            blobs.add(make_test_blob(test_id(1), "wide"));
            manager.reload(test_id(1));
            manager.flush();
            CHECK(car.version() == carBefore);
            CHECK(garage.version() == garageBefore);
        }
        SUBCASE("when one that had failed loads after all") {
            pipeline_fixture fixture(0, asset_type_flags::DEPENDENTS_HOLD_COPY);
            conjure::testing::log_capture logs = {};
            logs.allow_errors();
            asset_manager &manager = *fixture.manager;
            auto source = std::make_unique<memory_asset_source>();
            memory_asset_source &blobs = *source;
            blobs.add(make_test_blob(test_id(2), "car", {test_id(1)}));
            manager.swap_source(std::move(source));
            const asset_handle car = manager.load(test_id(2));
            manager.flush();
            REQUIRE(car.state() == asset_state::LOADED);
            REQUIRE(manager.state_of(test_id(1)) == asset_state::FAILED);
            const u32 carBefore = car.version();

            blobs.add(make_test_blob(test_id(1), "wheel"));
            manager.retry_failed(test_id(1));
            manager.flush();
            CHECK(manager.state_of(test_id(1)) == asset_state::LOADED);
            CHECK(car.version() == carBefore + 1);
        }
        SUBCASE("a failed one is tried again") {
            pipeline_fixture fixture(0, asset_type_flags::DEPENDENTS_HOLD_COPY);
            conjure::testing::log_capture logs = {};
            logs.allow_errors();
            asset_manager &manager = *fixture.manager;
            memory_asset_source &blobs = build(fixture);
            const asset_handle wheel = manager.load(test_id(1));
            manager.flush();
            controls().failFinalise = true;
            const asset_handle car = manager.load(test_id(2));
            manager.flush();
            REQUIRE(car.state() == asset_state::FAILED);
            controls().failFinalise = false;

            blobs.add(make_test_blob(test_id(1), "wide"));
            manager.reload(test_id(1));
            manager.flush();
            CHECK(car.state() == asset_state::LOADED);
        }
        SUBCASE("two that depend on each other do not wake each other without end") {
            pipeline_fixture fixture(0, asset_type_flags::DEPENDENTS_HOLD_COPY);
            conjure::testing::log_capture logs = {};
            logs.allow_errors();
            asset_manager &manager = *fixture.manager;
            auto source = std::make_unique<memory_asset_source>();
            memory_asset_source &blobs = *source;
            blobs.add(make_test_blob(test_id(1), "wheel", {test_id(2)}));
            blobs.add(make_test_blob(test_id(2), "car", {test_id(1)}));
            manager.swap_source(std::move(source));
            const asset_handle wheel = manager.load(test_id(1));
            manager.flush();
            REQUIRE(wheel.state() == asset_state::FAILED);
            REQUIRE(manager.state_of(test_id(2)) == asset_state::FAILED);

            manager.retry_failed(test_id(1));
            const u32 calls = settle(manager);
            CHECK(calls < 64);
            CHECK(wheel.state() == asset_state::LOADED);
            CHECK(manager.state_of(test_id(2)) == asset_state::FAILED);
            // The one that is left out is named, with the way out of the circle.
            CHECK(logs.contains(core::log_level::ERR, "CYCLIC_DEPENDENCY"));
            CHECK(logs.contains(core::log_level::ERR, "put the file back"));
        }
        SUBCASE("one that holds it by itself and inside another loads once, after that other") {
            pipeline_fixture fixture(0, asset_type_flags::DEPENDENTS_HOLD_COPY);
            asset_manager &manager = *fixture.manager;
            memory_asset_source &blobs = build(fixture);
            // A level that holds the wheel and the garage, and is asked for first, so that its slot comes first.
            blobs.add(make_test_blob(test_id(5), "level", {test_id(1), test_id(3)}));
            const asset_handle level = manager.load(test_id(5));
            manager.flush();
            const asset_handle garage = manager.make_handle(test_id(3));
            REQUIRE(level.state() == asset_state::LOADED);
            REQUIRE(garage.state() == asset_state::LOADED);
            const u32 levelBefore = level.version();
            const u32 garageBefore = garage.version();

            blobs.add(make_test_blob(test_id(1), "wide"));
            manager.reload(test_id(1));
            manager.flush();
            CHECK(garage.version() == garageBefore + 1);
            CHECK(level.version() == levelBefore + 1);
            CHECK(level.state() == asset_state::LOADED);
        }
        SUBCASE("a blocking load of one that is loaded waits for what is loading inside it") {
            pipeline_fixture fixture(0, asset_type_flags::DEPENDENTS_HOLD_COPY);
            asset_manager &manager = *fixture.manager;
            memory_asset_source &blobs = build(fixture);
            const asset_handle garage = manager.load(test_id(3));
            manager.flush();
            const asset_handle wheel = manager.make_handle(test_id(1));
            const asset_handle car = manager.make_handle(test_id(2));
            const u32 carBefore = car.version();
            const u32 garageBefore = garage.version();

            // The wheel is asked to load again, and the garage is asked for before any update ran.
            blobs.add(make_test_blob(test_id(1), "wide"));
            manager.reload(test_id(1));
            REQUIRE(garage.state() == asset_state::LOADED);
            CONJURE_REQUIRE_OK(manager.load_blocking(test_id(3)));
            CHECK(CONJURE_REQUIRE_NOT_NULL(wheel.get<test_asset>()).content == "wide");
            CHECK(car.version() == carBefore + 1);
            CHECK(garage.version() == garageBefore + 1);
            CHECK(garage.state() == asset_state::LOADED);
            manager.flush();
            CHECK(garage.version() == garageBefore + 1);
        }
    }

    TEST_CASE("asset_manager - a second change during a reload that then fails still reaches what holds a copy "
              "[parallel]") {
        pipeline_fixture fixture(2, asset_type_flags::DEPENDENTS_HOLD_COPY);
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        asset_manager &manager = *fixture.manager;
        auto source = source_with({{test_id(1), "wheel"}, {test_id(5), std::string(UNHOLDABLE_CONTENT)}});
        memory_asset_source &blobs = *source;
        blobs.add(make_test_blob(test_id(2), "car", {test_id(1)}));
        blobs.add(make_test_blob(test_id(3), "garage", {test_id(2)}));
        manager.swap_source(std::move(source));
        const asset_handle garage = manager.load(test_id(3));
        manager.flush();
        const asset_handle car = manager.make_handle(test_id(2));
        REQUIRE(garage.state() == asset_state::LOADED);
        const u32 carBefore = car.version();
        const u32 garageBefore = garage.version();

        // The car's reload has read its second version and parks in load_cpu.
        blobs.add(make_test_blob(test_id(2), "second", {test_id(1)}));
        const u32 loadsBefore = controls().loadCpuCalls.load();
        controls().blockLoadCpu = true;
        manager.reload(test_id(2));
        manager.update();
        REQUIRE(conjure::testing::spin_until_polls(
          [&] { return controls().loadCpuCalls.load() > loadsBefore; }, MAX_POLLS
        ));
        // A third version arrives meanwhile, and it cannot be put together.
        blobs.add(make_test_blob(test_id(2), "third", {test_id(5)}));
        manager.reload(test_id(2));
        controls().blockLoadCpu = false;
        manager.flush();
        REQUIRE(car.state() == asset_state::LOADED);
        CHECK(CONJURE_REQUIRE_NOT_NULL(car.get<test_asset>()).content == "second");
        CHECK(car.version() == carBefore + 1);
        // The garage holds a copy of the car: it has taken the second version, which is the one in use.
        CHECK(garage.version() == garageBefore + 1);
        CHECK(garage.state() == asset_state::LOADED);
    }
}
