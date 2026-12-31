#include "conjure/testing/doctest.h"
#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/spin.h"
#include "assets_test_support.h"

#include "conjure/assets/asset_manager.h"
#include "conjure/core/jobs/dedicated_thread.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <format>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::assets;
using namespace conjure::assets::testing;

namespace {
    struct load_fixture {
        pipeline_fixture pipeline;
        memory_asset_source *source = nullptr;

        load_fixture(u32 workers = 0) :
            pipeline(workers) {
            auto owned = std::make_unique<memory_asset_source>();
            source = owned.get();
            pipeline.manager->swap_source(std::move(owned));
        }

        asset_manager &manager() {
            return *pipeline.manager;
        }

        void add(const asset_id &id, std::string_view content, std::vector<asset_id> dependencies = {}) {
            source->add(make_test_blob(id, content, std::move(dependencies)));
        }
    };

    struct event_log {
        std::vector<asset_event> events = {};
        std::vector<core::error> errors = {};
        asset_subscription subscription = {};

        explicit event_log(asset_manager &manager) {
            subscription = manager.subscribe([this](const asset_event &event) {
                events.push_back(event);
                errors.emplace_back(event.error != nullptr ? *event.error : core::error());
                events.back().error = nullptr;
            });
        }

        usize count(asset_event_kind kind) const {
            usize total = 0;
            for (const asset_event &event : events) {
                if (event.kind == kind) {
                    ++total;
                }
            }
            return total;
        }
    };

    /// <summary>
    /// Sets a flag when the scope ends, so jobs that spin on it are let go on every way out of a case: a fixture
    /// that joins its workers would otherwise wait for them for ever. Declared after the fixture and the manager,
    /// so it runs before their destructors.
    /// </summary>
    class open_at_exit {
        private:
            std::atomic<bool> *mFlag = nullptr;

        public:
            explicit open_at_exit(std::atomic<bool> &flag) :
                mFlag(&flag) {}
            ~open_at_exit() {
                mFlag->store(true, std::memory_order_release);
            }

            open_at_exit(const open_at_exit &) = delete;
            open_at_exit &operator=(const open_at_exit &) = delete;
    };

    /// <summary>
    /// A manager with desc's timing settings on the fixture's job system, with the test types and a
    /// source of its own holding the test blobs 1 to blobCount.
    /// </summary>
    std::unique_ptr<asset_manager> make_timed_manager(load_fixture &fixture, asset_manager_desc desc, u64 blobCount) {
        desc.jobs = &fixture.pipeline.jobs;
        auto source = std::make_unique<memory_asset_source>();
        for (u64 index = 1; index <= blobCount; ++index) {
            source->add(make_test_blob(test_id(index), "n" + std::to_string(index)));
        }
        desc.source = std::move(source);
        auto manager = std::make_unique<asset_manager>(std::move(desc));
        register_test_types(manager->types());
        return manager;
    }
}

namespace {

    /// <summary>
    /// The component id holding_loader treats as one its payloads hold values of.
    /// </summary>
    constexpr u16 HELD_COMPONENT = 7;

    u32 sHeldValuesDestroyed = 0;            // held_value destructors run
    std::array<u32, 2> sHeldReleases = {};   // per asset_payload_stage, releases that destroyed a value
    u32 sHoldingLoads = 0;
    u32 sHoldingFinalises = 0;

    /// <summary>
    /// Stands for a component value a module's code made: counts its destruction.
    /// </summary>
    struct held_value {
        held_value() = default;
        held_value(const held_value &) = delete;
        held_value &operator=(const held_value &) = delete;
        ~held_value() {
            ++sHeldValuesDestroyed;
        }
    };

    /// <summary>
    /// A payload (intermediate and published) that holds one such value until it is released.
    /// </summary>
    struct holding_asset {
        std::string content = {};
        std::unique_ptr<held_value> held = nullptr;
    };

    void reset_holding_counters() {
        sHeldValuesDestroyed = 0;
        sHeldReleases = {};
        sHoldingLoads = 0;
        sHoldingFinalises = 0;
    }
}

CONJURE_DECLARE_ASSET_TYPE(holding_asset, "conjure.test.holding");

namespace {

    /// <summary>
    /// Loader of holding_asset: every output, published payload and fallback holds a value of HELD_COMPONENT, which
    /// release_component_values destroys (as the scene loaders do with a module's component values).
    /// </summary>
    class holding_loader final : public typed_asset_loader<holding_asset, holding_asset> {
        public:
            [[nodiscard]] bool release_component_values(
              asset_payload &object,
              asset_payload_stage stage,
              std::span<const u16> componentIds
            ) const override {
                holding_asset *asset = payload_as<holding_asset>(object);
                const bool named =
                  std::find(componentIds.begin(), componentIds.end(), HELD_COMPONENT) != componentIds.end();
                if (asset == nullptr || asset->held == nullptr || !named) {
                    return false;
                }
                asset->held.reset();
                ++sHeldReleases.at(static_cast<usize>(stage));
                return true;
            }

        protected:
            [[nodiscard]] core::result<holding_asset> load_cpu_typed(
              const load_context &,
              std::span<const std::byte> payloadBytes
            ) const override {
                ++sHoldingLoads;
                return holding_asset{text_of(payloadBytes), std::make_unique<held_value>()};
            }

            [[nodiscard]] core::result<holding_asset> finalise_typed(
              const finalise_context &,
              holding_asset &&intermediate
            ) const override {
                ++sHoldingFinalises;
                return std::move(intermediate);
            }

            [[nodiscard]] std::optional<holding_asset> create_fallback_typed() const override {
                return holding_asset{"fallback", std::make_unique<held_value>()};
            }
    };

    /// <summary>
    /// A manager on the fixture's inline job system that finalises one slot per update, with holding_asset blobs
    /// "one" (test_id(1)) and "two" (test_id(2)).
    /// </summary>
    std::unique_ptr<asset_manager> make_holding_manager(load_fixture &fixture) {
        asset_manager_desc desc = {};
        desc.jobs = &fixture.pipeline.jobs;
        desc.finaliseBudgetSeconds = 0.0;
        auto source = std::make_unique<memory_asset_source>();
        source->add(make_test_blob(test_id(1), "one", {}, asset_type_traits<holding_asset>::id()));
        source->add(make_test_blob(test_id(2), "two", {}, asset_type_traits<holding_asset>::id()));
        desc.source = std::move(source);
        auto manager = std::make_unique<asset_manager>(std::move(desc));
        CONJURE_REQUIRE_OK(manager->types().register_type(
          make_asset_type_desc<holding_asset>(std::make_unique<holding_loader>(), 1)
        ));
        return manager;
    }

    constexpr usize INTERMEDIATE_STAGE = static_cast<usize>(asset_payload_stage::INTERMEDIATE);
    constexpr usize PUBLISHED_STAGE = static_cast<usize>(asset_payload_stage::PUBLISHED);
}

TEST_SUITE("assets/asset_manager_load") {

    TEST_CASE("load - an async load reaches LOADED through update and fires LOADED once") {
        for (const u32 workers : {0u, 4u}) {
            CAPTURE(workers);
            load_fixture fixture(workers);
            fixture.add(test_id(1), "one");
            event_log events(fixture.manager());

            const asset_ref<test_asset> ref = fixture.manager().bind<test_asset>(test_id(1));
            asset_handle handle = fixture.manager().load(test_id(1));
            CHECK(handle.state() == asset_state::QUEUED);
            CHECK(fixture.manager().stats().pending == 1);
            CHECK(ref.get() == nullptr);

            fixture.manager().flush();
            CHECK(handle.state() == asset_state::LOADED);
            CHECK(CONJURE_REQUIRE_NOT_NULL(ref.get()).content == "one");
            CHECK(CONJURE_REQUIRE_NOT_NULL(ref.get()).finaliseCount == 1);
            CHECK(ref.version() == 1);
            CHECK(fixture.manager().stats().loaded == 1);
            CHECK(fixture.manager().stats().pending == 0);
            CHECK(fixture.manager().stats().bytesResident == 3);
            REQUIRE(events.events.size() == 1);
            CHECK(events.events[0].kind == asset_event_kind::LOADED);
            CHECK(events.events[0].id == test_id(1));
            CHECK(events.events[0].type == asset_type_traits<test_asset>::id());
            CHECK(events.events[0].version == 1);
            CHECK(controls().loadCpuCalls.load() == 1);
            CHECK(controls().finaliseCalls.load() == 1);
        }
    }

    TEST_CASE("load - re-requesting a queued or loaded asset is idempotent") {
        load_fixture fixture = {};
        fixture.add(test_id(1), "one");
        asset_handle first = fixture.manager().load(test_id(1));
        asset_handle second = fixture.manager().load(test_id(1));
        CHECK(first == second);
        CHECK(first.slot()->strongRefs.load() == 2);
        fixture.manager().flush();
        asset_handle third = fixture.manager().load(test_id(1));
        CHECK(third.state() == asset_state::LOADED);
        CHECK(controls().loadCpuCalls.load() == 1);
        CHECK(fixture.manager().stats().loaded == 1);
    }

    TEST_CASE("load - the finalise budget decides how many ready slots one update finalises") {
        f64 budgetSeconds = 0.0;
        u64 loadedPerUpdate = 1;
        SUBCASE("a budget of 0 finalises one") {
            budgetSeconds = 0.0;
        }
        SUBCASE("a negative budget counts as 0") {
            budgetSeconds = -1.0;
        }
        SUBCASE("negative infinity counts as 0") {
            budgetSeconds = -std::numeric_limits<f64>::infinity();
        }
        SUBCASE("NaN counts as 0") {
            budgetSeconds = std::numeric_limits<f64>::quiet_NaN();
        }
        SUBCASE("infinity is held at the longest duration and finalises all") {
            budgetSeconds = std::numeric_limits<f64>::infinity();
            loadedPerUpdate = 3;
        }
        SUBCASE("a budget beyond the longest duration is held there") {
            budgetSeconds = 1.0e15;
            loadedPerUpdate = 3;
        }
        CAPTURE(budgetSeconds);
        CAPTURE(loadedPerUpdate);

        load_fixture fixture = {};
        asset_manager_desc desc = {};
        desc.finaliseBudgetSeconds = budgetSeconds;
        const std::unique_ptr<asset_manager> manager = make_timed_manager(fixture, std::move(desc), 3);
        std::vector<asset_handle> handles = {};
        for (u64 index = 1; index <= 3; ++index) {
            handles.push_back(manager->load(test_id(index)));
        }

        // Each update dispatches (inline jobs complete), drains and finalises up to the budget.
        for (u64 update = 1; update <= 3; ++update) {
            CAPTURE(update);
            manager->update();
            CHECK(manager->stats().loaded == std::min<u64>(3, update * loadedPerUpdate));
        }
        handles.clear();
    }

    TEST_CASE("load - priorities decide the finalise order, FIFO within a level") {
        load_fixture fixture = {};
        asset_manager_desc desc = {};
        desc.jobs = &fixture.pipeline.jobs;
        desc.finaliseBudgetSeconds = 0.0;
        auto source = std::make_unique<memory_asset_source>();
        for (u64 index = 1; index <= 4; ++index) {
            source->add(make_test_blob(test_id(index), "p"));
        }
        desc.source = std::move(source);
        asset_manager manager(std::move(desc));
        register_test_types(manager.types());
        std::vector<asset_id> order = {};
        const asset_subscription subscription = manager.subscribe([&order](const asset_event &event) {
            order.push_back(event.id);
        });

        asset_handle low = manager.load(test_id(1), asset_load_priority::LOW);
        asset_handle normalA = manager.load(test_id(2), asset_load_priority::NORMAL);
        asset_handle high = manager.load(test_id(3), asset_load_priority::HIGH);
        asset_handle normalB = manager.load(test_id(4), asset_load_priority::NORMAL);
        manager.flush();
        REQUIRE(order.size() == 4);
        CHECK(order[0] == test_id(3));
        CHECK(order[1] == test_id(2));
        CHECK(order[2] == test_id(4));
        CHECK(order[3] == test_id(1));
        manager.unsubscribe(subscription);
    }

    TEST_CASE("regression - F307 waiting to finalise on a shared dependency allocates nothing per update [parallel]") {
        parking_controls parking = {};
        pipeline_fixture fixture(1);
        park_release release(parking);
        asset_manager &manager = *fixture.manager;
        auto source = std::make_unique<parking_source>(parking, park_point::READ);
        source->inner().add(make_test_blob(test_id(1), "first", {test_id(3)}));
        source->inner().add(make_test_blob(test_id(2), "second", {test_id(3)}));
        source->inner().add(make_test_blob(test_id(3), "shared"));
        manager.swap_source(std::move(source));

        const asset_handle first = manager.load(test_id(1));
        const asset_handle second = manager.load(test_id(2));
        manager.update();
        fixture.jobs.wait_idle();
        // The first update may already have drained either parent. Drain both and hold the next read.
        parking.park = true;
        manager.update();
        manager.update();
        REQUIRE(first.state() == asset_state::FINALISING);
        REQUIRE(second.state() == asset_state::FINALISING);
        REQUIRE(manager.state_of(test_id(3)) == asset_state::LOADING);
        constexpr u32 MAX_POLLS = 60'000'000;
        const auto reading = [&parking] { return parking.callsInProgress.load() != 0; };
        REQUIRE(conjure::testing::spin_until_polls(reading, MAX_POLLS));

        for (u32 pass = 0; pass < 3; ++pass) {
            CONJURE_CHECK_NO_ALLOCATIONS(manager.update());
            CHECK(first.state() == asset_state::FINALISING);
            CHECK(second.state() == asset_state::FINALISING);
        }
        parking.park = false;
        manager.flush();
        CHECK(first.state() == asset_state::LOADED);
        CHECK(second.state() == asset_state::LOADED);
        CHECK(manager.stats().pending == 0);
    }

    TEST_CASE("regression - F307 budgeted finalisation keeps priority and FIFO as new work arrives") {
        load_fixture fixture = {};
        asset_manager_desc desc = {};
        desc.jobs = &fixture.pipeline.jobs;
        desc.finaliseBudgetSeconds = 0.0;
        auto source = std::make_unique<memory_asset_source>();
        source->add(make_test_blob(test_id(1), "parent", {test_id(2)}));
        for (u64 index = 2; index <= 7; ++index) {
            source->add(make_test_blob(test_id(index), "ready"));
        }
        desc.source = std::move(source);
        asset_manager manager(std::move(desc));
        register_test_types(manager.types());
        event_log observed(manager);

        const asset_handle parent = manager.load(test_id(1), asset_load_priority::HIGH);
        const asset_handle low = manager.load(test_id(3), asset_load_priority::LOW);
        const asset_handle first = manager.load(test_id(6), asset_load_priority::NORMAL);
        const asset_handle second = manager.load(test_id(5), asset_load_priority::NORMAL);
        manager.update();
        REQUIRE(parent.state() == asset_state::FINALISING);
        REQUIRE(manager.state_of(test_id(2)) == asset_state::QUEUED);
        REQUIRE(first.state() == asset_state::LOADED);
        REQUIRE(second.state() == asset_state::FINALISING);
        REQUIRE(low.state() == asset_state::FINALISING);
        REQUIRE(observed.events.size() == 1);
        CHECK(observed.events.front().id == test_id(6));

        // The dependency inherited HIGH. Once it completes, the parent precedes the later HIGH request.
        const asset_handle lateNormal = manager.load(test_id(4), asset_load_priority::NORMAL);
        const asset_handle lateHigh = manager.load(test_id(7), asset_load_priority::HIGH);
        const std::array<asset_id, 6> remaining = {
          test_id(2), test_id(1), test_id(7), test_id(5), test_id(4), test_id(3)
        };
        for (const asset_id &id : remaining) {
            const usize before = observed.events.size();
            manager.update();
            REQUIRE(observed.events.size() == before + 1);
            CHECK(observed.events.back().kind == asset_event_kind::LOADED);
            CHECK(observed.events.back().id == id);
        }
        CHECK(lateHigh.state() == asset_state::LOADED);
        CHECK(lateNormal.state() == asset_state::LOADED);
        CHECK(manager.stats().pending == 0);
        manager.unsubscribe(observed.subscription);
    }

    TEST_CASE("regression - F307 a cycle failed by a blocking load leaves no stale place in the finalise queue") {
        conjure::testing::log_capture logs = {};
        load_fixture fixture = {};
        asset_manager_desc desc = {};
        desc.jobs = &fixture.pipeline.jobs;
        desc.finaliseBudgetSeconds = 0.0;
        auto source = std::make_unique<memory_asset_source>();
        memory_asset_source &blobs = *source;
        blobs.add(make_test_blob(test_id(1), "cyclic", {test_id(3)}));
        blobs.add(make_test_blob(test_id(2), "peer", {test_id(3)}));
        blobs.add(make_test_blob(test_id(3), "shared", {test_id(1)}));
        desc.source = std::move(source);
        asset_manager manager(std::move(desc));
        register_test_types(manager.types());
        event_log observed(manager);

        const asset_handle cyclic = manager.load(test_id(1));
        const asset_handle peer = manager.load(test_id(2));
        manager.update();
        REQUIRE(cyclic.state() == asset_state::FINALISING);
        REQUIRE(peer.state() == asset_state::FINALISING);
        REQUIRE(manager.state_of(test_id(3)) == asset_state::QUEUED);

        // Discover the cycle between updates. The peer can now use the failed dependency's fallback.
        CONJURE_CHECK_ERROR(manager.load_blocking(test_id(3)), assets_error::CYCLIC_DEPENDENCY);
        REQUIRE(cyclic.state() == asset_state::FAILED);
        REQUIRE(manager.state_of(test_id(3)) == asset_state::FAILED);
        blobs.add(make_test_blob(test_id(1), "repaired"));
        manager.retry_failed(test_id(1));

        // The repaired stage returns before the next pass. Only the older peer gets this frame's budget.
        manager.update();
        CHECK(peer.state() == asset_state::LOADED);
        CHECK(cyclic.state() == asset_state::FINALISING);
        CHECK(observed.count(asset_event_kind::FAILED) == 2);
        REQUIRE(observed.count(asset_event_kind::LOADED) == 1);
        CHECK(observed.events.back().id == test_id(2));
        manager.update();
        CHECK(cyclic.state() == asset_state::LOADED);
        CHECK(observed.events.back().id == test_id(1));
        CHECK(logs.count(core::log_level::WARN) == 3);   // both cycle members and the peer's fallback
        CHECK(manager.stats().pending == 0);
        manager.unsubscribe(observed.subscription);
    }

    TEST_CASE("load - raising the priority of a queued load takes effect") {
        load_fixture fixture = {};
        asset_manager_desc desc = {};
        desc.jobs = &fixture.pipeline.jobs;
        desc.finaliseBudgetSeconds = 0.0;
        auto source = std::make_unique<memory_asset_source>();
        source->add(make_test_blob(test_id(1), "a"));
        source->add(make_test_blob(test_id(2), "b"));
        desc.source = std::move(source);
        asset_manager manager(std::move(desc));
        register_test_types(manager.types());
        std::vector<asset_id> order = {};
        const asset_subscription subscription = manager.subscribe([&order](const asset_event &event) {
            order.push_back(event.id);
        });
        asset_handle first = manager.load(test_id(1), asset_load_priority::LOW);
        asset_handle second = manager.load(test_id(2), asset_load_priority::LOW);
        asset_handle again = manager.load(test_id(2), asset_load_priority::HIGH);
        manager.flush();
        REQUIRE(order.size() == 2);
        CHECK(order[0] == test_id(2));
        CHECK(order[1] == test_id(1));
        manager.unsubscribe(subscription);
    }

    TEST_CASE("load_blocking - succeeds inline, dependencies first, and returns the error of a failure") {
        load_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        fixture.add(test_id(1), "leaf");
        fixture.add(test_id(2), "root", {test_id(1)});

        core::result<asset_handle> root = fixture.manager().load_blocking(test_id(2));
        CONJURE_REQUIRE_OK(root);
        CHECK(root.value().state() == asset_state::LOADED);
        CHECK(fixture.manager().state_of(test_id(1)) == asset_state::LOADED);
        CHECK(CONJURE_REQUIRE_NOT_NULL(root.value().get<test_asset>()).content == "root");
        CHECK(fixture.manager().stats().pending == 0);

        // Already LOADED: returns immediately.
        CONJURE_REQUIRE_OK(fixture.manager().load_blocking(test_id(2)));
        CHECK(controls().loadCpuCalls.load() == 2);

        CONJURE_CHECK_ERROR(fixture.manager().load_blocking(test_id(9)), assets_error::NOT_FOUND);
        CHECK(fixture.manager().state_of(test_id(9)) == asset_state::FAILED);
        CONJURE_CHECK_ERROR(fixture.manager().load_blocking(test_id(9)), assets_error::NOT_FOUND);
        CONJURE_CHECK_ERROR(fixture.manager().load_blocking(asset_id()), core::error_code::INVALID_ARGUMENT);
    }

    TEST_CASE("asset_manager - dispatch starts a batch without publishing or reporting it") {
        load_fixture fixture = {};
        fixture.add(test_id(1), "first");
        fixture.add(test_id(2), "second");
        auto &manager = fixture.manager();
        const auto first = manager.load(test_id(1));
        const auto second = manager.load(test_id(2));
        u32 events = 0;
        const auto watch = manager.subscribe([&](const asset_event &) { ++events; });
        manager.dispatch_queued();
        CHECK(first.state() == asset_state::LOADING);
        CHECK(second.state() == asset_state::LOADING);
        CHECK(manager.stats().jobsInFlight == 2);
        CHECK(events == 0);
        manager.flush();
        CHECK(first.state() == asset_state::LOADED);
        CHECK(second.state() == asset_state::LOADED);
        CHECK(events == 2);
        manager.unsubscribe(watch);
    }

    TEST_CASE("load_blocking - a shared deadline can expire without cancelling an asynchronous request") {
        load_fixture fixture = {};
        fixture.add(test_id(1), "payload");
        asset_manager &manager = fixture.manager();
        const auto keep = manager.load(test_id(1));
        CONJURE_CHECK_ERROR(manager.finish_load_before(keep, {}), assets_error::TIMEOUT);
        CHECK(keep.state() != asset_state::LOADED);
        manager.flush();
        CHECK(keep.state() == asset_state::LOADED);
        CONJURE_REQUIRE_OK(manager.finish_load_before(keep, manager.blocking_deadline()));
    }

    TEST_CASE("finish_load_before - a zero manager budget leaves the undispatched slot queued") {
        load_fixture fixture = {};
        asset_manager_desc desc = {};
        desc.blockingTimeoutSeconds = 0.0;
        const auto manager = make_timed_manager(fixture, std::move(desc), 2);
        const auto keep = manager->load(test_id(1));
        // The caller allows all the time in the world. The manager's own deadline has already passed.
        const auto later = std::chrono::steady_clock::time_point::max();
        CONJURE_CHECK_ERROR(manager->finish_load_before(keep, later), assets_error::TIMEOUT);
        CHECK(keep.state() == asset_state::QUEUED);
        CHECK(controls().loadCpuCalls.load() == 0);
        manager->flush();
        CHECK(keep.state() == asset_state::LOADED);
        CONJURE_REQUIRE_OK(manager->load_blocking(test_id(2)));
    }

    TEST_CASE("load_blocking - inside a frame it is permitted and warns once per frame") {
        load_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        fixture.add(test_id(1), "a");
        fixture.add(test_id(2), "b");
        fixture.manager().begin_frame(1);
        CONJURE_REQUIRE_OK(fixture.manager().load_blocking(test_id(1)));
        CONJURE_REQUIRE_OK(fixture.manager().load_blocking(test_id(2)));
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, "hitch"));
        fixture.manager().end_frame();
        fixture.manager().begin_frame(2);
        fixture.manager().reload(test_id(1));
        CONJURE_REQUIRE_OK(fixture.manager().load_blocking(test_id(1)));
        CHECK(logs.count(core::log_level::WARN) == 2);
        fixture.manager().end_frame();
    }

    TEST_CASE("regression - code sweep F736 load_blocking that a tool expects logs no hitch and keeps the frame's "
              "WARN for the next unexpected one") {
        load_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        fixture.add(test_id(1), "a");
        fixture.add(test_id(2), "b");
        fixture.add(test_id(3), "c");
        fixture.manager().begin_frame(1);
        const core::result<asset_handle> expected =
          fixture.manager().load_blocking(test_id(1), blocking_load_warning::EXPECTED);
        CONJURE_REQUIRE_OK(expected);
        CHECK(expected.value().state() == asset_state::LOADED);
        CHECK(CONJURE_REQUIRE_NOT_NULL(expected.value().get<test_asset>()).content == "a");
        CHECK(logs.count(core::log_level::WARN) == 0);
        // The expected load did not use up the frame's WARN: the next default one still reports itself.
        CONJURE_REQUIRE_OK(fixture.manager().load_blocking(test_id(2)));
        CHECK(logs.count(core::log_level::WARN) == 1);
        CONJURE_REQUIRE_OK(fixture.manager().load_blocking(test_id(3), blocking_load_warning::WARN_INSIDE_FRAME));
        CHECK(logs.count(core::log_level::WARN) == 1);
        fixture.manager().end_frame();
        // A failure is reported the same way whichever warning was asked for.
        logs.allow_errors();
        CONJURE_CHECK_ERROR(
          fixture.manager().load_blocking(test_id(9), blocking_load_warning::EXPECTED),
          assets_error::NOT_FOUND
        );
    }

    TEST_CASE("load_blocking - takes over a queued load and waits for an in-flight job [parallel]") {
        load_fixture fixture(4);
        fixture.add(test_id(1), "queued");
        fixture.add(test_id(2), "in flight");
        asset_handle queued = fixture.manager().load(test_id(1));
        CHECK(queued.state() == asset_state::QUEUED);
        CONJURE_REQUIRE_OK(fixture.manager().load_blocking(test_id(1)));
        CHECK(queued.state() == asset_state::LOADED);
        fixture.manager().flush();
        CHECK(controls().loadCpuCalls.load() == 1);

        controls().blockLoadCpu = true;
        asset_handle inFlight = fixture.manager().load(test_id(2));
        fixture.manager().update();
        CHECK(inFlight.state() == asset_state::LOADING);
        CHECK(fixture.manager().stats().jobsInFlight == 1);
        // A worker has to hold the job before the call: one still queued is run by the caller itself, and
        // the call would not show the wait for a job in flight.
        REQUIRE(conjure::testing::spin_until_polls([] { return controls().loadCpuCalls == 2; }));
        controls().blockLoadCpu = false;
        CONJURE_REQUIRE_OK(fixture.manager().load_blocking(test_id(2)));
        CHECK(inFlight.state() == asset_state::LOADED);
        CHECK(fixture.manager().stats().jobsInFlight == 0);
    }

    TEST_CASE("load_blocking - times out when the job owning the slot does not finish [parallel]") {
        f64 timeoutSeconds = 0.0;
        SUBCASE("a timeout of 0") {
            timeoutSeconds = 0.0;
        }
        SUBCASE("a negative timeout counts as 0") {
            timeoutSeconds = -1.0;
        }
        SUBCASE("negative infinity counts as 0") {
            timeoutSeconds = -std::numeric_limits<f64>::infinity();
        }
        SUBCASE("NaN counts as 0") {
            timeoutSeconds = std::numeric_limits<f64>::quiet_NaN();
        }
        CAPTURE(timeoutSeconds);

        load_fixture fixture(4);
        asset_manager_desc desc = {};
        desc.blockingTimeoutSeconds = timeoutSeconds;
        const std::unique_ptr<asset_manager> manager = make_timed_manager(fixture, std::move(desc), 1);

        controls().blockLoadCpu = true;
        asset_handle handle = manager->load(test_id(1));
        manager->update();
        REQUIRE(handle.state() == asset_state::LOADING);
        CONJURE_CHECK_ERROR(manager->load_blocking(test_id(1)), assets_error::TIMEOUT);
        CHECK(handle.state() == asset_state::LOADING);
        controls().blockLoadCpu = false;
        manager->flush();
        CHECK(handle.state() == asset_state::LOADED);
        handle.reset();
    }

    TEST_CASE("load_blocking - an infinite timeout waits for the job owning the slot [parallel]") {
        // The conversion that holds infinity at 1e9 s is pinned exactly by test_durations.cpp; this case
        // shows that load_blocking waits on the converted timeout instead of timing out at once.
        load_fixture fixture(4);
        asset_manager_desc desc = {};
        desc.blockingTimeoutSeconds = std::numeric_limits<f64>::infinity();
        const std::unique_ptr<asset_manager> manager = make_timed_manager(fixture, std::move(desc), 1);

        controls().blockLoadCpu = true;
        asset_handle handle = manager->load(test_id(1));
        manager->update();
        REQUIRE(handle.state() == asset_state::LOADING);

        // A worker has to hold the job before the call: one still queued is run by the caller itself, and
        // the call would not wait at all. Without the signal the job is released before the case fails, or
        // the manager's shutdown would wait for it for ever.
        const bool workerHoldsJob = conjure::testing::spin_until_polls([] { return controls().loadCpuCalls == 1; });
        if (!workerHoldsJob) {
            controls().blockLoadCpu = false;
        }
        REQUIRE(workerHoldsJob);

        // The job is released once load_blocking has logged its in-frame WARN, which it does right
        // before it sets its deadline and waits. This depends on that order in
        // asset_manager.cpp (state::load_blocking): were the WARN moved after the wait or removed,
        // the job would never be released and the case would hang until the CTest timeout.
        conjure::testing::log_capture logs = {};
        manager->begin_frame(1);
        core::jobs::dedicated_thread release("release-load", [&logs](std::stop_token stop) {
            while (!stop.stop_requested() && !logs.contains(core::log_level::WARN, "is a hitch")) {
                std::this_thread::yield();
            }
            controls().blockLoadCpu = false;
        });
        const core::result<asset_handle> loaded = manager->load_blocking(test_id(1));
        release.request_stop();
        release.join();
        manager->end_frame();
        CONJURE_REQUIRE_OK(loaded);
        CHECK(handle.state() == asset_state::LOADED);
        handle.reset();
    }

    TEST_CASE("load_blocking - a dependency timeout leaves the dependent to the async pipeline [parallel]") {
        load_fixture fixture(4);
        asset_manager_desc desc = {};
        desc.jobs = &fixture.pipeline.jobs;
        desc.blockingTimeoutSeconds = 0.0;
        auto source = std::make_unique<memory_asset_source>();
        source->add(make_test_blob(test_id(1), "dependent", {test_id(2)}));
        source->add(make_test_blob(test_id(2), "dependency"));
        desc.source = std::move(source);
        asset_manager manager(std::move(desc));
        register_test_types(manager.types());

        // A finishes its stage and waits in FINALISING; the load of B it queued is then held in
        // load_cpu, so load_blocking(A) times out on B.
        // Each wait step blocks in wait_idle() until the worker jobs have run, so a loaded machine
        // that leaves a worker unscheduled for a while slows the case down instead of failing it.
        asset_handle dependent = manager.load(test_id(1));
        for (u32 step = 0; step < 100 && dependent.state() != asset_state::FINALISING; ++step) {
            fixture.pipeline.jobs.wait_idle();
            manager.update();
        }
        REQUIRE(dependent.state() == asset_state::FINALISING);
        REQUIRE(manager.state_of(test_id(2)) == asset_state::QUEUED);
        controls().blockLoadCpu = true;
        manager.update();
        CHECK(manager.state_of(test_id(2)) == asset_state::LOADING);   // no REQUIRE: B's job must be released
        CONJURE_CHECK_ERROR(manager.load_blocking(test_id(1)), assets_error::TIMEOUT);
        CHECK(dependent.state() == asset_state::FINALISING);

        // Once B lands, the normal pipeline finalises A.
        controls().blockLoadCpu = false;
        for (u32 step = 0; step < 100 && !dependent.is_terminal(); ++step) {
            fixture.pipeline.jobs.wait_idle();
            manager.update();
        }
        CHECK(dependent.state() == asset_state::LOADED);
        CHECK(manager.state_of(test_id(2)) == asset_state::LOADED);
        dependent.reset();
    }

    TEST_CASE("regression - code sweep F584 load_blocking runs a load queued behind busy workers instead of timing "
              "out [parallel]") {
        constexpr u32 WORKER_COUNT = 4;
        std::atomic<bool> gatesOpen = false;
        std::atomic<u32> gatesEntered = 0;
        load_fixture fixture(WORKER_COUNT);
        asset_manager_desc desc = {};
        desc.blockingTimeoutSeconds = 10.0;
        const std::unique_ptr<asset_manager> manager = make_timed_manager(fixture, std::move(desc), 1);
        const open_at_exit release(gatesOpen);

        // Every worker sits in a gate, so nothing the manager schedules is taken by one.
        std::array<core::jobs::job_handle, WORKER_COUNT> gates = {};
        for (core::jobs::job_handle &gate : gates) {
            gate = fixture.pipeline.jobs.schedule([&gatesOpen, &gatesEntered] {
                gatesEntered.fetch_add(1);
                while (!gatesOpen.load(std::memory_order_acquire)) {
                    std::this_thread::yield();
                }
            });
        }
        REQUIRE(conjure::testing::spin_until_polls([&gatesEntered] { return gatesEntered.load() == WORKER_COUNT; }));

        // update() dispatches the load: the slot is LOADING and its job is queued behind the gates. Without the
        // update() the slot would still be QUEUED, which load_blocking has always run inline.
        asset_handle handle = manager->load(test_id(1));
        manager->update();
        REQUIRE(handle.state() == asset_state::LOADING);
        REQUIRE(manager->stats().jobsInFlight == 1);

        // The caller runs the queued job itself. Before, it yielded until the timeout and failed with TIMEOUT
        // while its own job sat in the queue. A timeout of 0 would not do here: a passed deadline takes no job.
        CONJURE_REQUIRE_OK(manager->load_blocking(test_id(1)));
        CHECK(handle.state() == asset_state::LOADED);
        CHECK(controls().loadCpuCalls.load() == 1);
        CHECK(manager->stats().jobsInFlight == 0);
        CHECK(gatesEntered.load() == WORKER_COUNT);

        gatesOpen.store(true, std::memory_order_release);
        fixture.pipeline.jobs.wait_idle();
        handle.reset();
    }

    TEST_CASE("load - an unknown uuid fails with NOT_FOUND and logs an ERROR once") {
        load_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        event_log events(fixture.manager());
        asset_handle handle = fixture.manager().load(test_id(1));
        fixture.manager().flush();
        CHECK(handle.state() == asset_state::FAILED);
        CHECK(handle.is_terminal());
        CHECK(handle.get<test_asset>() == nullptr);
        REQUIRE(fixture.manager().last_error(test_id(1)) != nullptr);
        CHECK(fixture.manager().last_error(test_id(1))->is(assets_error::NOT_FOUND));
        REQUIRE(events.events.size() == 1);
        CHECK(events.events[0].kind == asset_event_kind::FAILED);
        CHECK(events.errors[0].is(assets_error::NOT_FOUND));
        CHECK(logs.count(core::log_level::ERR) == 1);

        fixture.manager().retry_failed(test_id(1));
        fixture.manager().flush();
        CHECK(handle.state() == asset_state::FAILED);
        CHECK(logs.count(core::log_level::ERR) == 1);
        CHECK(events.count(asset_event_kind::FAILED) == 2);

        // load() does not retry a FAILED slot; retry_failed after the blob appears does.
        fixture.add(test_id(1), "late");
        asset_handle again = fixture.manager().load(test_id(1));
        fixture.manager().flush();
        CHECK(again.state() == asset_state::FAILED);
        fixture.manager().retry_failed(test_id(1));
        fixture.manager().flush();
        CHECK(again.state() == asset_state::LOADED);
        CHECK(fixture.manager().last_error(test_id(1)) == nullptr);
    }

    TEST_CASE("load - a corrupt blob, a type mismatch and loader failures end FAILED with the right code") {
        load_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();

        cooked_blob corrupt = make_test_blob(test_id(1), "corrupt");
        corrupt.header.type = make_asset_type_id("conjure.test.unregistered");
        fixture.source->add(std::move(corrupt));
        asset_handle noLoader = fixture.manager().load(test_id(1));

        // Bound as other_asset before the source knows the uuid; the blob then says test_asset.
        static_cast<void>(fixture.manager().bind<other_asset>(test_id(2)));
        fixture.add(test_id(2), "wrong type");
        asset_handle mismatch = fixture.manager().load(test_id(2));
        fixture.manager().flush();
        CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.manager().last_error(test_id(1))).is(assets_error::NO_LOADER));
        CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.manager().last_error(test_id(2))).is(assets_error::TYPE_MISMATCH));

        fixture.add(test_id(3), "cpu fails");
        controls().failLoadCpu = true;
        asset_handle cpu = fixture.manager().load(test_id(3));
        fixture.manager().flush();
        controls().failLoadCpu = false;
        CHECK(cpu.state() == asset_state::FAILED);
        CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.manager().last_error(test_id(3))).is(assets_error::LOAD_FAILED));

        fixture.add(test_id(4), "finalise fails");
        controls().failFinalise = true;
        asset_handle finalise = fixture.manager().load(test_id(4));
        fixture.manager().flush();
        controls().failFinalise = false;
        CHECK(finalise.state() == asset_state::FAILED);
        CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.manager().last_error(test_id(4))).is(assets_error::FINALISE_FAILED));
        CHECK(fixture.manager().stats().failed == 4);
        CHECK(logs.count(core::log_level::ERR) == 0);   // only NOT_FOUND is an ERROR; these WARN
    }

    TEST_CASE("regression - code sweep F185 a blob cooked with another type version fails with TYPE_VERSION_MISMATCH") {
        for (const u32 workers : {0u, 4u}) {
            CAPTURE(workers);
            load_fixture fixture(workers);
            // test_asset is registered as version 1; one blob claims a newer version, one an older.
            cooked_blob newer = make_test_blob(test_id(1), "newer");
            newer.header.typeVersion = 2;
            fixture.source->add(std::move(newer));
            cooked_blob older = make_test_blob(test_id(2), "older");
            older.header.typeVersion = 0;
            fixture.source->add(std::move(older));
            fixture.add(test_id(3), "current");

            asset_handle newerHandle = fixture.manager().load(test_id(1));
            asset_handle olderHandle = fixture.manager().load(test_id(2));
            asset_handle current = fixture.manager().load(test_id(3));
            fixture.manager().flush();

            CHECK(newerHandle.state() == asset_state::FAILED);
            CHECK(olderHandle.state() == asset_state::FAILED);
            CHECK(
              CONJURE_REQUIRE_NOT_NULL(fixture.manager().last_error(test_id(1))).is(assets_error::TYPE_VERSION_MISMATCH)
            );
            CHECK(
              CONJURE_REQUIRE_NOT_NULL(fixture.manager().last_error(test_id(2))).is(assets_error::TYPE_VERSION_MISMATCH)
            );
            CHECK(current.state() == asset_state::LOADED);
            // The loader never saw the stale payloads.
            CHECK(controls().loadCpuCalls.load() == 1);

            CONJURE_CHECK_ERROR(fixture.manager().load_blocking(test_id(1)), assets_error::TYPE_VERSION_MISMATCH);
        }
    }

    TEST_CASE("load - dependencies finalise before dependents and residency follows the root") {
        for (const u32 workers : {0u, 4u}) {
            CAPTURE(workers);
            load_fixture fixture(workers);
            fixture.add(test_id(1), "texture");
            fixture.add(test_id(2), "material", {test_id(1)});
            fixture.add(test_id(3), "model", {test_id(2), test_id(1)});
            std::vector<asset_id> order = {};
            const asset_subscription subscription = fixture.manager().subscribe([&order](const asset_event &event) {
                if (event.kind == asset_event_kind::LOADED) {
                    order.push_back(event.id);
                }
            });

            asset_handle model = fixture.manager().load(test_id(3));
            fixture.manager().flush();
            REQUIRE(order.size() == 3);
            CHECK(order[0] == test_id(1));
            CHECK(order[1] == test_id(2));
            CHECK(order[2] == test_id(3));
            CHECK(CONJURE_REQUIRE_NOT_NULL(model.get<test_asset>()).dependencies.size() == 2);

            // Dependencies are held by the root: collect releases the whole tree once the root goes.
            CHECK(fixture.manager().collect() == 0);
            CHECK(fixture.manager().state_of(test_id(1)) == asset_state::LOADED);
            model.reset();
            CHECK(fixture.manager().collect() == 3);
            CHECK(fixture.manager().state_of(test_id(1)) == asset_state::UNLOADED);
            CHECK(fixture.manager().state_of(test_id(2)) == asset_state::UNLOADED);
            fixture.manager().unsubscribe(subscription);
        }
    }

    TEST_CASE("load - a failed dependency does not fail the dependent and warns once") {
        load_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        fixture.add(test_id(2), "dependent", {test_id(1)});
        asset_handle dependent = fixture.manager().load(test_id(2));
        fixture.manager().flush();
        CHECK(dependent.state() == asset_state::LOADED);
        CHECK(fixture.manager().state_of(test_id(1)) == asset_state::FAILED);
        CHECK(logs.contains(core::log_level::WARN, "failed to load; it will read the fallback"));
        const asset_ref<test_asset> missing = fixture.manager().bind<test_asset>(test_id(1));
        CHECK(missing.get() == nullptr);
        CHECK(fixture.manager().get_or_fallback(missing)->content == "fallback");

        fixture.manager().reload(test_id(2));
        fixture.manager().flush();
        CHECK(logs.count(core::log_level::WARN) >= 1);
    }

    TEST_CASE("load - a dependency cycle fails every member with CYCLIC_DEPENDENCY") {
        for (const bool blocking : {false, true}) {
            CAPTURE(blocking);
            load_fixture fixture = {};
            conjure::testing::log_capture logs = {};
            fixture.add(test_id(1), "a", {test_id(2)});
            fixture.add(test_id(2), "b", {test_id(3)});
            fixture.add(test_id(3), "c", {test_id(1)});
            fixture.add(test_id(4), "outside", {test_id(1)});
            if (blocking) {
                CONJURE_CHECK_ERROR(fixture.manager().load_blocking(test_id(1)), assets_error::CYCLIC_DEPENDENCY);
            } else {
                asset_handle a = fixture.manager().load(test_id(1));
                fixture.manager().flush();
                CHECK(a.state() == asset_state::FAILED);
            }
            for (u64 index = 1; index <= 3; ++index) {
                CAPTURE(index);
                CHECK(fixture.manager().state_of(test_id(index)) == asset_state::FAILED);
                REQUIRE(fixture.manager().last_error(test_id(index)) != nullptr);
                CHECK(fixture.manager().last_error(test_id(index))->is(assets_error::CYCLIC_DEPENDENCY));
            }
            asset_handle outside = fixture.manager().load(test_id(4));
            fixture.manager().flush();
            CHECK(outside.state() == asset_state::LOADED);
        }
    }

    TEST_CASE("regression - a reversed dependency reloads without a false cycle or a leaked job [parallel]") {
        // With inline jobs both reload completions drain in dispatch order: A's fresh list says
        // "B" while B's in-flight reload still carries its stale list "A", which the old check
        // walked and reported as a cycle; B's skipped completion then kept jobsInFlight at 1.
        for (const u32 workers : {0u, 4u}) {
            CAPTURE(workers);
            load_fixture fixture(workers);
            conjure::testing::log_capture logs = {};
            fixture.add(test_id(1), "a");
            fixture.add(test_id(2), "b", {test_id(1)});
            event_log events(fixture.manager());
            asset_handle a = fixture.manager().load(test_id(1));
            asset_handle b = fixture.manager().load(test_id(2));
            fixture.manager().flush();
            REQUIRE(a.state() == asset_state::LOADED);
            REQUIRE(b.state() == asset_state::LOADED);

            fixture.add(test_id(1), "a2", {test_id(2)});
            fixture.add(test_id(2), "b2");
            fixture.manager().reload(test_id(1));
            fixture.manager().reload(test_id(2));
            fixture.manager().flush();

            CHECK(events.count(asset_event_kind::RELOAD_FAILED) == 0);
            CHECK(events.count(asset_event_kind::RELOADED) == 2);
            CHECK(a.state() == asset_state::LOADED);
            CHECK(b.state() == asset_state::LOADED);
            CHECK(CONJURE_REQUIRE_NOT_NULL(a.get<test_asset>()).content == "a2");
            CHECK(CONJURE_REQUIRE_NOT_NULL(b.get<test_asset>()).content == "b2");
            CHECK(CONJURE_REQUIRE_NOT_NULL(a.get<test_asset>()).dependencies == std::vector<asset_id>{test_id(2)});
            CHECK(fixture.manager().stats().jobsInFlight == 0);
            CHECK(fixture.manager().stats().pending == 0);
            CHECK(logs.count(core::log_level::WARN) == 0);

            // Dispatch concurrency is intact: a burst of loads all reach LOADED.
            std::vector<asset_id> ids = {};
            for (u64 index = 10; index < 10 + DEFAULT_MAX_JOBS_IN_FLIGHT * 2; ++index) {
                ids.push_back(test_id(index));
                fixture.add(test_id(index), "n");
            }
            asset_load_batch batch = fixture.manager().load_batch(ids);
            fixture.manager().flush();
            CHECK(batch.loaded_count() == ids.size());
            CHECK(fixture.manager().stats().jobsInFlight == 0);
        }
    }

    TEST_CASE("regression - a real cycle between reloading members is still reported") {
        load_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        fixture.add(test_id(1), "a");
        fixture.add(test_id(2), "b", {test_id(1)});
        asset_handle a = fixture.manager().load(test_id(1));
        asset_handle b = fixture.manager().load(test_id(2));
        fixture.manager().flush();
        event_log events(fixture.manager());

        fixture.add(test_id(1), "a2", {test_id(2)});
        fixture.add(test_id(2), "b2", {test_id(1)});
        fixture.manager().reload(test_id(1));
        fixture.manager().reload(test_id(2));
        fixture.manager().flush();
        CHECK(events.count(asset_event_kind::RELOAD_FAILED) == 2);
        CHECK(a.state() == asset_state::LOADED);   // failed reloads keep the old payloads
        CHECK(CONJURE_REQUIRE_NOT_NULL(a.get<test_asset>()).content == "a");
        CHECK(CONJURE_REQUIRE_NOT_NULL(b.get<test_asset>()).content == "b");
        REQUIRE(fixture.manager().last_error(test_id(1)) != nullptr);
        CHECK(fixture.manager().last_error(test_id(1))->is(assets_error::CYCLIC_DEPENDENCY));
        CHECK(fixture.manager().stats().jobsInFlight == 0);
        CHECK(fixture.manager().stats().pending == 0);
    }

    TEST_CASE("asset_manager - the load hook runs before a load, a batch, a blocking load and the dependencies") {
        load_fixture fixture = {};
        const asset_id root = test_id(1);
        const asset_id middle = test_id(2);
        const asset_id leaf = test_id(3);
        const asset_id single = test_id(4);
        std::vector<std::vector<asset_id>> told = {};
        // Nothing is in the source until the hook hears of it, as with an asset whose import was deferred.
        fixture.manager().set_load_hook([&](std::span<const asset_id> ids) {
            told.emplace_back(ids.begin(), ids.end());
            for (const asset_id &id : ids) {
                if (id == root) {
                    fixture.add(root, "root", {middle, leaf});
                } else if (id == middle) {
                    fixture.add(middle, "middle", {leaf});
                } else {
                    fixture.add(id, "x");
                }
            }
        });

        SUBCASE("load") {
            const asset_handle handle = fixture.manager().load(root);
            CHECK(told == std::vector<std::vector<asset_id>>{{root}});
            fixture.manager().flush();
            CHECK(handle.state() == asset_state::LOADED);
            CHECK(fixture.manager().state_of(leaf) == asset_state::LOADED);
            CHECK(told == std::vector<std::vector<asset_id>>{{root}, {middle, leaf}, {leaf}});
        }
        SUBCASE("load_batch") {
            const std::array<asset_id, 2> ids = {single, leaf};
            const asset_load_batch batch = fixture.manager().load_batch(ids);
            CHECK(told == std::vector<std::vector<asset_id>>{{single, leaf}});
            fixture.manager().flush();
            CHECK(batch.is_complete());
            CHECK(fixture.manager().state_of(single) == asset_state::LOADED);
        }
        SUBCASE("load_blocking") {
            CONJURE_REQUIRE_OK(fixture.manager().load_blocking(root));
            CHECK(fixture.manager().state_of(middle) == asset_state::LOADED);
            CHECK(told == std::vector<std::vector<asset_id>>{{root}, {middle, leaf}, {leaf}});
        }
        SUBCASE("a load that was queued before the hook was set") {
            fixture.manager().set_load_hook({});
            const asset_handle early = fixture.manager().load(single);
            std::vector<asset_id> heard = {};
            fixture.manager().set_load_hook([&](std::span<const asset_id> ids) {
                heard.assign(ids.begin(), ids.end());
                for (const asset_id &id : ids) {
                    fixture.add(id, "x");
                }
            });
            CHECK(heard == std::vector<asset_id>{single});
            fixture.manager().flush();
            CHECK(early.state() == asset_state::LOADED);
            heard.clear();
            fixture.manager().set_load_hook([&](std::span<const asset_id> ids) {
                heard.assign(ids.begin(), ids.end());
            });
            CHECK(heard.empty());   // nothing waits now
        }
        SUBCASE("not after it was taken away") {
            fixture.add(single, "x");
            fixture.manager().set_load_hook({});
            CONJURE_REQUIRE_OK(fixture.manager().load_blocking(single));
            CHECK(told.empty());
        }
        SUBCASE("not after shutdown") {
            fixture.manager().shutdown();
            const asset_handle handle = fixture.manager().load(single);
            CHECK(told.empty());
        }
    }

    TEST_CASE("load_batch - progress and completion") {
        load_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        asset_manager_desc desc = {};
        desc.jobs = &fixture.pipeline.jobs;
        desc.finaliseBudgetSeconds = 0.0;
        auto source = std::make_unique<memory_asset_source>();
        source->add(make_test_blob(test_id(1), "a"));
        source->add(make_test_blob(test_id(2), "b"));
        desc.source = std::move(source);
        asset_manager manager(std::move(desc));
        register_test_types(manager.types());

        const std::vector<asset_id> ids = {test_id(1), test_id(2), test_id(3)};
        asset_load_batch batch = manager.load_batch(ids, asset_load_priority::HIGH);
        CHECK(batch.size() == 3);
        CHECK_FALSE(batch.is_complete());
        CHECK(batch.progress() == 0.0f);
        manager.update();
        CHECK(batch.progress() > 0.0f);
        CHECK_FALSE(batch.is_complete());
        manager.flush();
        CHECK(batch.is_complete());
        CHECK(batch.progress() == 1.0f);
        CHECK(batch.loaded_count() == 2);
        CHECK(batch.handles()[2].state() == asset_state::FAILED);
        batch = asset_load_batch();
        CHECK(manager.collect() == 2);
    }

    TEST_CASE("collect - unloads only zero-ref unpinned slots, releases dependency handles and fires UNLOADED") {
        load_fixture fixture = {};
        fixture.add(test_id(1), "leaf");
        fixture.add(test_id(2), "root", {test_id(1)});
        fixture.add(test_id(3), "held");
        fixture.add(test_id(4), "pinned");
        event_log events(fixture.manager());
        const asset_ref<test_asset> leafRef = fixture.manager().bind<test_asset>(test_id(1));
        asset_handle root = fixture.manager().load(test_id(2));
        asset_handle held = fixture.manager().load(test_id(3));
        asset_handle pinned = fixture.manager().load(test_id(4));
        fixture.manager().pin(test_id(4), true);
        fixture.manager().flush();
        CHECK(fixture.manager().stats().loaded == 4);
        CHECK(leafRef.version() == 1);

        root.reset();
        pinned.reset();
        CHECK(fixture.manager().collect() == 2);
        CHECK(fixture.manager().state_of(test_id(2)) == asset_state::UNLOADED);
        CHECK(fixture.manager().state_of(test_id(1)) == asset_state::UNLOADED);
        CHECK(fixture.manager().state_of(test_id(3)) == asset_state::LOADED);
        CHECK(fixture.manager().state_of(test_id(4)) == asset_state::LOADED);
        CHECK(leafRef.get() == nullptr);
        CHECK(leafRef.version() == 2);
        CHECK(fixture.manager().stats().retired == 2);
        fixture.manager().update();
        CHECK(events.count(asset_event_kind::UNLOADED) == 2);
        CHECK(fixture.manager().collect() == 0);
        CHECK(fixture.manager().stats().loaded == 2);
    }

    TEST_CASE("publish - a retired payload is destroyed after exactly RETIRE_FRAMES frames") {
        load_fixture fixture = {};
        fixture.source->add(make_test_blob(test_id(1), "v1", {}, asset_type_traits<counted_asset>::id()));
        asset_handle handle = fixture.manager().load(test_id(1));
        fixture.manager().begin_frame(10);
        fixture.manager().flush();
        fixture.manager().end_frame();
        const counted_asset *first = handle.get<counted_asset>();
        REQUIRE(first != nullptr);
        CHECK(first->content == "v1");
        CHECK(controls().liveCountedAssets.load() == 1);

        fixture.source->add(make_test_blob(test_id(1), "v2", {}, asset_type_traits<counted_asset>::id()));
        fixture.manager().begin_frame(11);
        fixture.manager().reload(test_id(1));
        fixture.manager().flush();
        fixture.manager().end_frame();
        CHECK(handle.get<counted_asset>() != first);
        CHECK(CONJURE_REQUIRE_NOT_NULL(handle.get<counted_asset>()).content == "v2");
        CHECK(handle.version() == 2);
        CHECK(fixture.manager().stats().retired == 1);
        CHECK(first->content == "v1");   // still alive: valid until the end of the next frame
        CHECK(controls().liveCountedAssets.load() == 2);

        fixture.manager().begin_frame(12);
        fixture.manager().update();
        fixture.manager().end_frame();
        CHECK(fixture.manager().stats().retired == 1);
        CHECK(controls().liveCountedAssets.load() == 2);

        fixture.manager().begin_frame(13);
        fixture.manager().update();
        fixture.manager().end_frame();
        CHECK(fixture.manager().stats().retired == 0);
        CHECK(controls().liveCountedAssets.load() == 1);
    }

    TEST_CASE("regression - #347 an unread queued load or reload reads the latest blob exactly once") {
        load_fixture fixture = {};
        asset_manager &manager = fixture.manager();
        const asset_id id = test_id(1);
        fixture.add(id, "queued");
        const asset_handle held = manager.load(id);
        SUBCASE("before the first load") {
            REQUIRE(held.state() == asset_state::QUEUED);
        }
        SUBCASE("before a queued reload") {
            manager.flush();
            manager.reload(id);
            REQUIRE(held.state() == asset_state::RELOADING);
        }
        const u32 before = controls().loadCpuCalls;
        const auto version = held.version();
        event_log events(manager);
        fixture.add(id, "latest");
        manager.reload(id);
        manager.reload(id);
        manager.flush();
        CHECK(controls().loadCpuCalls == before + 1);
        CHECK(held.version() == version + 1);
        CHECK(events.count(asset_event_kind::LOADED) + events.count(asset_event_kind::RELOADED) == 1);
        REQUIRE(held.state() == asset_state::LOADED);
        CHECK(CONJURE_REQUIRE_NOT_NULL(held.get<test_asset>()).content == "latest");
    }

    TEST_CASE("regression - #347 refreshes after the first read coalesce into one more read [parallel]") {
        load_fixture fixture(1);
        asset_manager &manager = fixture.manager();
        const asset_id id = test_id(1);
        fixture.add(id, "queued");
        const asset_handle held = manager.load(id);
        REQUIRE(held.state() == asset_state::QUEUED);
        controls().blockLoadCpu = true;
        manager.update();
        REQUIRE(conjure::testing::spin_until_polls([] { return controls().loadCpuCalls == 1; }));
        fixture.add(id, "second");
        manager.reload(id);
        manager.reload(id);
        manager.reload(id);
        controls().blockLoadCpu = false;
        fixture.pipeline.jobs.wait_idle();
        SUBCASE("flush") {
            manager.flush();
        }
        SUBCASE("take over the outstanding work inline") {
            CONJURE_REQUIRE_OK(manager.load_blocking(id));
        }
        REQUIRE(held.state() == asset_state::LOADED);
        CHECK(CONJURE_REQUIRE_NOT_NULL(held.get<test_asset>()).content == "second");
        CHECK(held.version() == 2);
        CHECK(controls().loadCpuCalls == 2);
        CHECK(manager.stats().pending == 0);
    }

    TEST_CASE("regression - #347 a refresh survives failure of the earlier read [parallel]") {
        load_fixture fixture(1);
        asset_manager &manager = fixture.manager();
        const asset_id id = test_id(1);
        fixture.add(id, "first");
        const asset_handle held = manager.load(id);
        bool reloading = false;
        SUBCASE("a first load fails") {
            REQUIRE(held.state() == asset_state::QUEUED);
        }
        SUBCASE("a reload fails and keeps its original payload") {
            manager.flush();
            reloading = true;
            manager.reload(id);
        }

        event_log events(manager);
        const u32 before = controls().loadCpuCalls;
        controls().failLoadCpu = true;
        controls().blockLoadCpu = true;
        manager.update();
        REQUIRE(conjure::testing::spin_until_polls([before] { return controls().loadCpuCalls > before; }));
        fixture.add(id, "second");
        manager.reload(id);
        manager.reload(id);
        controls().blockLoadCpu = false;
        fixture.pipeline.jobs.wait_idle();
        controls().failLoadCpu = false;
        manager.flush();

        CHECK(controls().loadCpuCalls == before + 2);
        CHECK(events.count(reloading ? asset_event_kind::RELOAD_FAILED : asset_event_kind::FAILED) == 1);
        CHECK(events.count(reloading ? asset_event_kind::RELOADED : asset_event_kind::LOADED) == 1);
        CHECK(manager.last_error(id) == nullptr);
        REQUIRE(held.state() == asset_state::LOADED);
        CHECK(CONJURE_REQUIRE_NOT_NULL(held.get<test_asset>()).content == "second");
    }

    TEST_CASE("regression - #347 a refresh while waiting to finalise reaches blocking callers and dependents") {
        load_fixture fixture = {};
        asset_manager &manager = fixture.manager();
        const asset_id id = test_id(1);
        fixture.add(id, "first", {test_id(2)});
        fixture.add(test_id(2), "dependency");
        const asset_handle held = manager.load(id);
        manager.update();
        REQUIRE(held.state() == asset_state::FINALISING);
        fixture.add(id, "second");
        manager.reload(id);
        SUBCASE("flush publishes the new payload") {
            manager.flush();
        }
        SUBCASE("the blocking call finishes the new load inline") {
            CONJURE_REQUIRE_OK(manager.load_blocking(id));
        }
        SUBCASE("a blocking parent waits for the new dependency") {
            fixture.add(test_id(3), "parent", {id});
            CONJURE_REQUIRE_OK(manager.load_blocking(test_id(3)));
        }
        REQUIRE(held.state() == asset_state::LOADED);
        CHECK(CONJURE_REQUIRE_NOT_NULL(held.get<test_asset>()).content == "second");
        CHECK(held.version() == 1);
        // The blocking walk no longer needs the original dependency. Its existing request still runs.
        manager.flush();
        CHECK(manager.stats().pending == 0);
        CHECK(manager.state_of(test_id(2)) == asset_state::LOADED);
        CHECK(manager.collect() > 0);
        CHECK(manager.state_of(test_id(2)) == asset_state::UNLOADED);
    }

    TEST_CASE("regression - #347 a blocking refresh completes a retained dependency before returning") {
        load_fixture fixture = {};
        asset_manager &manager = fixture.manager();
        const asset_id id = test_id(1);
        const asset_id dependency = test_id(2);
        fixture.add(id, "first", {dependency});
        fixture.add(dependency, "dependency");
        const asset_handle held = manager.load(id);
        manager.update();
        REQUIRE(held.state() == asset_state::FINALISING);
        fixture.add(id, "second", {dependency});
        manager.reload(id);
        CONJURE_REQUIRE_OK(manager.load_blocking(id));
        REQUIRE(held.state() == asset_state::LOADED);
        CHECK(CONJURE_REQUIRE_NOT_NULL(held.get<test_asset>()).content == "second");
        CHECK(held.version() == 1);
        CHECK(manager.state_of(dependency) == asset_state::LOADED);
        CHECK(manager.stats().pending == 0);
        CHECK(manager.collect() == 0);
    }

    TEST_CASE("regression - #347 collect waits for the last requested refresh even without a handle [parallel]") {
        load_fixture fixture(1);
        asset_manager &manager = fixture.manager();
        const asset_id id = test_id(1);
        fixture.add(id, "resident");
        (void) manager.load(id);
        manager.flush();
        manager.reload(id);
        controls().blockLoadCpu = true;
        manager.update();
        REQUIRE(conjure::testing::spin_until_polls([] { return controls().loadCpuCalls == 2; }));
        manager.reload(id);
        controls().blockLoadCpu = false;
        fixture.pipeline.jobs.wait_idle();
        manager.update();
        CHECK(manager.collect() == 0);
        CHECK(manager.state_of(id) == asset_state::RELOADING);
        manager.flush();
        CHECK(controls().loadCpuCalls == 3);
        CHECK(manager.collect() == 1);
    }

    TEST_CASE("regression - #347 a blocking retry reports the last failure and does not keep retrying [parallel]") {
        load_fixture fixture(1);
        asset_manager &manager = fixture.manager();
        const asset_id id = test_id(1);
        fixture.add(id, "broken");
        const asset_handle held = manager.load(id);
        SUBCASE("CPU failure") {
            controls().failLoadCpu = true;
        }
        SUBCASE("finalise failure") {
            controls().failFinalise = true;
        }
        controls().blockLoadCpu = true;
        manager.update();
        REQUIRE(conjure::testing::spin_until_polls([] { return controls().loadCpuCalls == 1; }));
        manager.reload(id);
        controls().blockLoadCpu = false;
        fixture.pipeline.jobs.wait_idle();
        const auto loaded = manager.load_blocking(id);
        REQUIRE_FALSE(loaded.has_value());
        CHECK(held.state() == asset_state::FAILED);
        CHECK(controls().loadCpuCalls == 2);
        CHECK(manager.stats().pending == 0);
        const auto expected = controls().failLoadCpu ? assets_error::LOAD_FAILED : assets_error::FINALISE_FAILED;
        CHECK(loaded.get_error().is(expected));
    }

    TEST_CASE("regression - #347 reversing an edge before finalise never publishes the obsolete stage") {
        load_fixture fixture = {};
        asset_manager &manager = fixture.manager();
        const asset_id parent = test_id(1);
        const asset_id child = test_id(2);
        fixture.add(parent, "resident");
        const asset_handle held = manager.load(parent);
        SUBCASE("a first load waits to finalise") {
            REQUIRE(held.state() == asset_state::QUEUED);
        }
        SUBCASE("a reload waits to finalise") {
            manager.flush();
            manager.reload(parent);
        }
        const auto version = held.version();
        event_log events(manager);
        fixture.add(parent, "old", {child});
        fixture.add(child, "child");
        manager.update();
        REQUIRE(held.state() == (version == 0 ? asset_state::FINALISING : asset_state::RELOADING));
        REQUIRE(manager.state_of(child) == asset_state::QUEUED);

        // Reverse the dependency before the child's first read. Neither on-disk graph has a cycle.
        fixture.add(parent, "new");
        fixture.add(child, "child", {parent});
        manager.reload(parent);
        manager.reload(child);
        manager.flush();
        CHECK(events.count(asset_event_kind::FAILED) == 0);
        CHECK(events.count(asset_event_kind::RELOAD_FAILED) == 0);
        CHECK(held.version() == version + 1);
        REQUIRE(held.state() == asset_state::LOADED);
        CHECK(CONJURE_REQUIRE_NOT_NULL(held.get<test_asset>()).content == "new");
        CHECK(manager.state_of(child) == asset_state::LOADED);
        CHECK(manager.stats().pending == 0);
        CHECK(manager.stats().failed == 0);
    }

    TEST_CASE("regression - #347 a blocking cycle cannot consume a queued parent refresh twice [parallel]") {
        load_fixture fixture(1);
        asset_manager &manager = fixture.manager();
        event_log events(manager);
        const asset_id parent = test_id(1);
        const asset_id child = test_id(2);
        const asset_id sibling = test_id(3);
        // make_test_blob orders dependencies by id. The blocking walk must enter child first.
        REQUIRE(child < sibling);
        fixture.add(parent, "old", {child, sibling});
        const asset_handle held = manager.load(parent);
        controls().blockLoadCpu = true;
        manager.update();
        REQUIRE(conjure::testing::spin_until_polls([] { return controls().loadCpuCalls == 1; }));
        fixture.add(parent, "new");
        manager.reload(parent);
        fixture.add(child, "child", {parent});
        fixture.add(sibling, "sibling", {parent});
        controls().blockLoadCpu = false;
        fixture.pipeline.jobs.wait_idle();

        // Dispatch the sibling before draining the parent's old result. That drain queues child.
        controls().blockLoadCpu = true;
        const asset_handle other = manager.load(sibling);
        manager.update();
        REQUIRE(conjure::testing::spin_until_polls([] { return controls().loadCpuCalls == 2; }));
        REQUIRE(held.state() == asset_state::FINALISING);
        REQUIRE(manager.state_of(child) == asset_state::QUEUED);
        manager.update();
        REQUIRE(manager.state_of(child) == asset_state::LOADING);
        controls().blockLoadCpu = false;
        // Only the one worker can take child until it enters load_cpu. A wait_idle any earlier could
        // let the main thread steal that job and reverse the order of the two completions.
        REQUIRE(conjure::testing::spin_until_polls([] { return controls().loadCpuCalls == 3; }));
        fixture.pipeline.jobs.wait_idle();

        // Waiting for child drains sibling first. Sibling's back edge retires the old parent stage.
        // Child's back edge then reaches the same parent, still on the stack but already queued again.
        CONJURE_CHECK_OK(manager.load_blocking(parent));
        CHECK(held.state() == asset_state::LOADED);
        manager.flush();
        manager.update();   // deliver blocking events even when nothing was left to flush
        CHECK(events.count(asset_event_kind::FAILED) == 0);
        CHECK(manager.state_of(child) == asset_state::LOADED);
        CHECK(other.state() == asset_state::LOADED);
        CHECK(manager.stats().pending == 0);
        CHECK(CONJURE_REQUIRE_NOT_NULL(held.get<test_asset>()).content == "new");
    }

    TEST_CASE("regression - #347 a blocking child defers its retry until its obsolete parent unwinds [parallel]") {
        load_fixture fixture(1);
        asset_manager &manager = fixture.manager();
        event_log events(manager);
        const asset_id parent = test_id(1);
        const asset_id child = test_id(2);
        const asset_id leaf = test_id(3);
        fixture.add(parent, "old parent", {child});
        fixture.add(child, "old child", {leaf});
        const asset_handle held = manager.load(parent);
        controls().blockLoadCpu = true;
        manager.update();
        REQUIRE(conjure::testing::spin_until_polls([] { return controls().loadCpuCalls == 1; }));
        fixture.add(parent, "new parent");
        manager.reload(parent);
        controls().blockLoadCpu = false;
        fixture.pipeline.jobs.wait_idle();
        manager.update();
        REQUIRE(held.state() == asset_state::FINALISING);
        REQUIRE(manager.state_of(child) == asset_state::QUEUED);

        controls().blockLoadCpu = true;
        manager.update();
        REQUIRE(conjure::testing::spin_until_polls([] { return controls().loadCpuCalls == 2; }));
        fixture.add(child, "new child", {parent});
        manager.reload(child);
        fixture.add(leaf, "leaf", {parent});
        controls().blockLoadCpu = false;
        fixture.pipeline.jobs.wait_idle();
        manager.update();
        const asset_handle refreshed = manager.load(child);
        REQUIRE(refreshed.state() == asset_state::FINALISING);
        REQUIRE(manager.state_of(leaf) == asset_state::QUEUED);

        // Reading leaf inline closes leaf -> old parent -> old child -> leaf. Both obsolete stages
        // now need retries. The new child refers to the parent that is still on the blocking stack.
        CONJURE_CHECK_OK(manager.load_blocking(parent));
        CHECK(CONJURE_REQUIRE_NOT_NULL(held.get<test_asset>()).content == "new parent");
        manager.flush();
        manager.update();
        CHECK(events.count(asset_event_kind::FAILED) == 0);
        CHECK(manager.state_of(leaf) == asset_state::LOADED);
        CHECK(manager.stats().pending == 0);
        REQUIRE(refreshed.state() == asset_state::LOADED);
        CHECK(CONJURE_REQUIRE_NOT_NULL(refreshed.get<test_asset>()).content == "new child");
    }

    TEST_CASE("regression - #347 restarting a middle dependency keeps its blocking ancestor valid [parallel]") {
        load_fixture fixture(1);
        asset_manager &manager = fixture.manager();
        const asset_id root = test_id(1);
        const asset_id middle = test_id(2);
        const asset_id leaf = test_id(3);
        fixture.add(root, "root", {middle});
        fixture.add(middle, "old middle", {leaf});
        fixture.add(leaf, "old leaf");
        bool resident = false;
        SUBCASE("the leaf has not been read") {
            REQUIRE(manager.state_of(leaf) == asset_state::UNLOADED);
        }
        SUBCASE("the leaf is already resident") {
            CONJURE_REQUIRE_OK(manager.load_blocking(leaf));
            resident = true;
        }
        event_log events(manager);
        const u32 before = controls().loadCpuCalls;
        const asset_handle held = manager.load(middle);
        controls().blockLoadCpu = true;
        manager.update();
        REQUIRE(conjure::testing::spin_until_polls([before] { return controls().loadCpuCalls > before; }));

        // The middle job has read its old dependency. Drop that edge before the leaf starts using the root.
        fixture.add(middle, "new middle");
        manager.reload(middle);
        fixture.add(leaf, "new leaf", {root});
        if (resident) {
            manager.reload(leaf);
        }
        controls().blockLoadCpu = false;
        fixture.pipeline.jobs.wait_idle();

        CONJURE_CHECK_OK(manager.load_blocking(root));
        CHECK(manager.state_of(root) == asset_state::LOADED);
        CHECK(held.state() == asset_state::LOADED);
        manager.flush();
        manager.update();
        CHECK(events.count(asset_event_kind::FAILED) == 0);
        CHECK(events.count(asset_event_kind::RELOAD_FAILED) == 0);
        CHECK(manager.stats().pending == 0);
        CHECK(manager.state_of(leaf) == asset_state::LOADED);
        CHECK(CONJURE_REQUIRE_NOT_NULL(held.get<test_asset>()).content == "new middle");
        const asset_handle latest = manager.load(leaf);
        CHECK(CONJURE_REQUIRE_NOT_NULL(latest.get<test_asset>()).content == "new leaf");
    }

    TEST_CASE("regression - #347 a cycle cannot fail the same resident parent twice [parallel]") {
        load_fixture fixture(1);
        asset_manager &manager = fixture.manager();
        const asset_id parent = test_id(1);
        const asset_id child = test_id(2);
        const asset_id sibling = test_id(3);
        REQUIRE(child < sibling);
        fixture.add(parent, "resident");
        const asset_handle held = manager.load(parent);
        manager.flush();
        REQUIRE(held.version() == 1);
        event_log events(manager);
        fixture.add(parent, "replacement", {child, sibling});
        fixture.add(child, "child", {parent});
        fixture.add(sibling, "sibling", {parent});

        // The blocking walk visits child first, but drains sibling first. Its cycle fails the reload.
        // Leave both completions undrained until the walk reaches child.
        controls().blockLoadCpu = true;
        const asset_handle other = manager.load(sibling);
        manager.update();
        REQUIRE(conjure::testing::spin_until_polls([] { return controls().loadCpuCalls == 2; }));
        const asset_handle first = manager.load(child);
        manager.update();
        controls().blockLoadCpu = false;
        REQUIRE(conjure::testing::spin_until_polls([] { return controls().loadCpuCalls == 3; }));
        fixture.pipeline.jobs.wait_idle();
        manager.reload(parent);
        CONJURE_CHECK_ERROR(manager.load_blocking(parent), assets_error::CYCLIC_DEPENDENCY);
        CHECK(held.state() == asset_state::LOADED);
        manager.flush();
        manager.update();
        CHECK(events.count(asset_event_kind::RELOAD_FAILED) == 1);
        CHECK(events.count(asset_event_kind::FAILED) == 1);
        CHECK(other.state() == asset_state::FAILED);
        CHECK(first.state() == asset_state::LOADED);
        CHECK(held.state() == asset_state::LOADED);
        CHECK(held.version() == 1);
        CHECK(CONJURE_REQUIRE_NOT_NULL(held.get<test_asset>()).content == "resident");
        CHECK(manager.stats().pending == 0);
    }

    TEST_CASE("regression - #347 a refreshed member of a real cycle is read again before both fail [parallel]") {
        load_fixture fixture(1);
        asset_manager &manager = fixture.manager();
        event_log events(manager);
        const asset_id first = test_id(1);
        const asset_id second = test_id(2);
        fixture.add(first, "first", {second});
        fixture.add(second, "second", {first});
        const asset_handle held = manager.load(first);
        controls().blockLoadCpu = true;
        manager.update();
        REQUIRE(conjure::testing::spin_until_polls([] { return controls().loadCpuCalls == 1; }));
        manager.reload(first);
        controls().blockLoadCpu = false;
        fixture.pipeline.jobs.wait_idle();
        SUBCASE("flush") {
            manager.flush();
        }
        SUBCASE("blocking load") {
            CONJURE_CHECK_ERROR(manager.load_blocking(first), assets_error::CYCLIC_DEPENDENCY);
        }
        CHECK(manager.stats().pending == 0);
        manager.update();   // deliver events from the blocking call
        CHECK(controls().loadCpuCalls == 3);
        CHECK(held.state() == asset_state::FAILED);
        CHECK(events.count(asset_event_kind::FAILED) == 2);
        for (const asset_id &id : {first, second}) {
            CHECK(manager.state_of(id) == asset_state::FAILED);
            CHECK(CONJURE_REQUIRE_NOT_NULL(manager.last_error(id)).is(assets_error::CYCLIC_DEPENDENCY));
            const auto failures = std::count_if(events.events.begin(), events.events.end(), [&id](const auto &event) {
                return event.kind == asset_event_kind::FAILED && event.id == id;
            });
            CHECK(failures == 1);
        }
        CHECK(manager.stats().pending == 0);
    }

    TEST_CASE("regression - #347 a waiting parent restarts before its queued child is read") {
        load_fixture fixture = {};
        asset_manager &manager = fixture.manager();
        const asset_id parent = test_id(1);
        const asset_id child = test_id(2);
        fixture.add(parent, "old", {child});
        fixture.add(child, "child", {parent});
        const asset_handle held = manager.load(parent);
        manager.update();
        REQUIRE(held.state() == asset_state::FINALISING);
        REQUIRE(manager.state_of(child) == asset_state::QUEUED);

        // The old parent depends on the child. Its replacement breaks the cycle before the child is read.
        fixture.add(parent, "new");
        manager.reload(parent);
        manager.reload(child);
        CONJURE_REQUIRE_OK(manager.load_blocking(parent));
        REQUIRE(held.state() == asset_state::LOADED);
        CHECK(CONJURE_REQUIRE_NOT_NULL(held.get<test_asset>()).content == "new");
        manager.flush();
        CHECK(manager.state_of(child) == asset_state::LOADED);
        CHECK(manager.stats().pending == 0);
        CHECK(manager.stats().failed == 0);
    }

    TEST_CASE("regression - #347 cancellation and retyping supersede a remembered refresh") {
        load_fixture fixture = {};
        asset_manager &manager = fixture.manager();
        const asset_id id = test_id(1);
        fixture.add(id, "first");
        asset_handle held = manager.load(id);
        manager.reload(id);
        SUBCASE("a fresh request after cancellation reads once") {
            held.reset();
            REQUIRE(manager.cancel_load(id));
            held = manager.load(id);
            manager.flush();
            CHECK(controls().loadCpuCalls == 1);
        }
        SUBCASE("the replacement type loads once") {
            fixture.source->add(make_test_blob(id, "new", {}, asset_type_traits<other_asset>::id()));
            manager.reload(id);
            manager.flush();
            CHECK(CONJURE_REQUIRE_NOT_NULL(held.get<other_asset>()).content == "new");
        }
        SUBCASE("shutdown drops both requests") {
            manager.shutdown();
            CHECK(held.state() == asset_state::UNLOADED);
            CHECK(controls().loadCpuCalls == 0);
            CHECK(manager.stats().pending == 0);
            return;
        }
        CHECK(held.version() == 1);
        CHECK(manager.stats().pending == 0);
    }

    TEST_CASE("reload - keeps the old payload published until the new one finalises, and on failure") {
        load_fixture fixture = {};
        fixture.add(test_id(1), "v1");
        event_log events(fixture.manager());
        const asset_ref<test_asset> ref = fixture.manager().bind<test_asset>(test_id(1));
        asset_handle handle = fixture.manager().load(test_id(1));
        fixture.manager().flush();
        const test_asset *old = ref.get();

        fixture.add(test_id(1), "v2");
        fixture.manager().reload(test_id(1));
        CHECK(ref.state() == asset_state::RELOADING);
        CHECK(ref.get() == old);
        CHECK(fixture.manager().stats().loaded == 1);
        fixture.manager().flush();
        CHECK(ref.state() == asset_state::LOADED);
        CHECK(ref.get() != old);
        CHECK(CONJURE_REQUIRE_NOT_NULL(ref.get()).content == "v2");
        CHECK(ref.version() == 2);
        CHECK(events.count(asset_event_kind::RELOADED) == 1);

        controls().failLoadCpu = true;
        fixture.manager().reload(test_id(1));
        fixture.manager().flush();
        controls().failLoadCpu = false;
        CHECK(ref.state() == asset_state::LOADED);
        CHECK(CONJURE_REQUIRE_NOT_NULL(ref.get()).content == "v2");
        CHECK(ref.version() == 2);
        CHECK(events.count(asset_event_kind::RELOAD_FAILED) == 1);
        REQUIRE(fixture.manager().last_error(test_id(1)) != nullptr);
        CHECK(fixture.manager().last_error(test_id(1))->is(assets_error::LOAD_FAILED));

        fixture.manager().reload(test_id(9));   // unknown: ignored
        fixture.manager().retry_failed(test_id(1));   // not FAILED: ignored
        CHECK(ref.state() == asset_state::LOADED);
    }

    TEST_CASE("regression - a reload that fails in finalise keeps the published payload's statistics") {
        load_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        fixture.add(test_id(1), "v1");
        asset_handle handle = fixture.manager().load(test_id(1));
        fixture.manager().flush();
        REQUIRE(handle.state() == asset_state::LOADED);
        const u64 bytesBefore = fixture.manager().stats().bytesResident;
        CHECK(bytesBefore == 2);

        fixture.add(test_id(1), std::string(64, 'x'));
        controls().failFinalise = true;
        fixture.manager().reload(test_id(1));
        fixture.manager().flush();
        controls().failFinalise = false;
        CHECK(handle.state() == asset_state::LOADED);
        CHECK(CONJURE_REQUIRE_NOT_NULL(handle.get<test_asset>()).content == "v1");
        CHECK(fixture.manager().stats().bytesResident == bytesBefore);
        REQUIRE(fixture.manager().last_error(test_id(1)) != nullptr);
        CHECK(fixture.manager().last_error(test_id(1))->is(assets_error::FINALISE_FAILED));

        // A reload that succeeds commits the new size.
        fixture.manager().reload(test_id(1));
        fixture.manager().flush();
        CHECK(CONJURE_REQUIRE_NOT_NULL(handle.get<test_asset>()).content == std::string(64, 'x'));
        CHECK(fixture.manager().stats().bytesResident == 64);
    }

    TEST_CASE("regression - collect clears the error of an earlier failed reload") {
        load_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        fixture.add(test_id(1), "v1");
        asset_handle handle = fixture.manager().load(test_id(1));
        fixture.manager().flush();
        controls().failFinalise = true;
        fixture.manager().reload(test_id(1));
        fixture.manager().flush();
        controls().failFinalise = false;
        REQUIRE(handle.state() == asset_state::LOADED);
        CHECK(fixture.manager().last_error(test_id(1)) != nullptr);

        handle.reset();
        CHECK(fixture.manager().collect() == 1);
        CHECK(fixture.manager().state_of(test_id(1)) == asset_state::UNLOADED);
        CHECK(fixture.manager().last_error(test_id(1)) == nullptr);
        CHECK(fixture.manager().stats().bytesResident == 0);
    }

    TEST_CASE("regression - a load batch stays complete while a member hot-reloads") {
        load_fixture fixture = {};
        fixture.add(test_id(1), "v1");
        asset_load_batch batch = fixture.manager().load_batch(std::vector<asset_id>{test_id(1)});
        fixture.manager().flush();
        REQUIRE(batch.is_complete());

        fixture.add(test_id(1), "v2");
        fixture.manager().reload(test_id(1));
        REQUIRE(fixture.manager().state_of(test_id(1)) == asset_state::RELOADING);
        CHECK(batch.is_complete());
        CHECK(batch.progress() == 1.0f);
        CHECK(batch.loaded_count() == 1);

        fixture.manager().flush();
        CHECK(batch.is_complete());
        CHECK(batch.loaded_count() == 1);
        CHECK(CONJURE_REQUIRE_NOT_NULL(batch.handles()[0].get<test_asset>()).content == "v2");
    }

    TEST_CASE("events - fire once each on the main thread in order, after finalisation") {
        load_fixture fixture(4);
        fixture.add(test_id(1), "a");
        fixture.add(test_id(2), "b", {test_id(1)});
        event_log events(fixture.manager());
        asset_handle handle = fixture.manager().load(test_id(2));
        fixture.manager().flush();
        REQUIRE(events.events.size() == 2);
        CHECK(events.events[0].id == test_id(1));
        CHECK(events.events[1].id == test_id(2));
        fixture.manager().update();
        CHECK(events.events.size() == 2);
    }

    TEST_CASE("flush - returns once every queued load is terminal [parallel]") {
        load_fixture fixture(4);
        for (u64 index = 1; index <= 64; ++index) {
            fixture.add(
              test_id(index),
              "n" + std::to_string(index),
              index > 1 ? std::vector<asset_id>{test_id(index - 1)} : std::vector<asset_id>{}
            );
        }
        asset_handle top = fixture.manager().load(test_id(64));
        fixture.manager().flush();
        CHECK(fixture.manager().stats().pending == 0);
        CHECK(fixture.manager().stats().loaded == 64);
        CHECK(fixture.manager().stats().jobsInFlight == 0);
        CHECK(CONJURE_REQUIRE_NOT_NULL(top.get<test_asset>()).content == "n64");
    }

    TEST_CASE("shutdown - with in-flight jobs waits, discards completions and resets queued slots [parallel]") {
        load_fixture fixture(4);
        for (u64 index = 1; index <= 12; ++index) {
            fixture.add(test_id(index), "n" + std::to_string(index));
        }
        controls().blockLoadCpu = true;
        std::vector<asset_handle> handles = {};
        for (u64 index = 1; index <= 12; ++index) {
            handles.push_back(fixture.manager().load(test_id(index)));
        }
        fixture.manager().update();
        CHECK(fixture.manager().stats().jobsInFlight == DEFAULT_MAX_JOBS_IN_FLIGHT);
        CHECK(fixture.manager().stats().pending == 12);

        controls().blockLoadCpu = false;
        fixture.manager().shutdown();
        CHECK(fixture.manager().stats().jobsInFlight == 0);
        CHECK(fixture.manager().stats().pending == 0);
        CHECK(fixture.manager().stats().loaded == 0);
        for (const asset_handle &handle : handles) {
            CHECK(handle.state() == asset_state::UNLOADED);
        }
    }

    TEST_CASE("load - 1000 blobs load through 4 workers [parallel]") {
        load_fixture fixture(4);
        std::vector<asset_id> ids = {};
        for (u64 index = 1; index <= 1000; ++index) {
            ids.push_back(test_id(index));
            fixture.add(test_id(index), "blob " + std::to_string(index));
        }
        asset_load_batch batch = fixture.manager().load_batch(ids);
        fixture.manager().flush();
        CHECK(batch.is_complete());
        CHECK(batch.loaded_count() == 1000);
        CHECK(fixture.manager().stats().loaded == 1000);
        CHECK(controls().loadCpuCalls.load() == 1000);
    }

    TEST_CASE("regression - code sweep F025 types registered and unregistered while loads are in flight [parallel]") {
        // Every load job looks its loader up on a worker; a module attach or detach meanwhile registers or removes
        // other types on the main thread, which used to rebuild the registry's index under those lookups.
        constexpr u64 BLOB_COUNT = 400;
        constexpr u32 MAX_ROUNDS = 100000;
        load_fixture fixture(4);
        std::vector<asset_id> ids = {};
        for (u64 index = 1; index <= BLOB_COUNT; ++index) {
            ids.push_back(test_id(index));
            fixture.add(test_id(index), "blob " + std::to_string(index));
        }
        asset_load_batch batch = fixture.manager().load_batch(ids);
        asset_type_registry &types = fixture.manager().types();

        u32 rounds = 0;
        while (!batch.is_complete() && rounds < MAX_ROUNDS) {
            asset_type_desc churn = {};
            churn.name = std::format("conjure.test.churn{}", rounds % 5);
            churn.id = make_asset_type_id(churn.name);
            const asset_type_id churnId = churn.id;
            CONJURE_REQUIRE_OK(types.register_type(std::move(churn)));
            CONJURE_REQUIRE_OK(types.unregister_type(churnId));
            fixture.manager().update();
            ++rounds;
        }
        fixture.manager().flush();

        CAPTURE(rounds);
        CHECK(batch.is_complete());
        CHECK(batch.loaded_count() == BLOB_COUNT);
        CHECK(fixture.manager().stats().loaded == BLOB_COUNT);
        CHECK(types.size() == 3);
    }

    TEST_CASE("regression - before-U0 W2 N4 a first load queued before its source knew the id keeps its type in use "
              "while its job runs [parallel]") {
        // load() asks the sources for the type; none knows the id yet, so the slot's type stays INVALID until the
        // job's blob header names it. Meanwhile the job runs the type's loader, so the type must not be removable.
        load_fixture fixture(4);
        asset_type_registry &types = fixture.manager().types();
        const asset_type_id testType = asset_type_traits<test_asset>::id();
        const asset_type_id otherType = asset_type_traits<other_asset>::id();
        asset_handle handle = fixture.manager().load(test_id(1));
        REQUIRE(fixture.manager().type_of(test_id(1)) == std::nullopt);
        fixture.add(test_id(1), "mounted late");
        controls().blockLoadCpu = true;
        fixture.manager().update();
        REQUIRE(handle.state() == asset_state::LOADING);
        REQUIRE(spin_until([]() {
            return controls().loadCpuCalls.load() != 0;
        }));

        SUBCASE("a source now knows the id: its type is in use, the others are not") {
            CHECK(types.is_in_use(testType));
            CHECK_FALSE(types.is_in_use(otherType));
            CONJURE_CHECK_ERROR(types.unregister_type(testType), core::error_code::INVALID_STATE);
        }
        SUBCASE("no source can tell the type any more: every type counts as in use") {
            CHECK(fixture.source->remove(test_id(1)));
            CHECK(types.is_in_use(testType));
            CHECK(types.is_in_use(otherType));
        }
        CHECK(types.find(testType) != nullptr);

        controls().blockLoadCpu = false;
        fixture.manager().flush();
        CHECK(handle.state() == asset_state::LOADED);
        CHECK(types.is_in_use(testType));
        CHECK_FALSE(types.is_in_use(otherType));
    }

    TEST_CASE("cancel_load - a queued load and one waiting in FINALISING return to UNLOADED and publish nothing") {
        load_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        fixture.add(test_id(1), "dependent", {test_id(2)});
        fixture.add(test_id(2), "dependency");
        event_log events(fixture.manager());
        asset_handle handle = fixture.manager().load(test_id(1));

        SUBCASE("queued: its job never runs, even once the source lost the asset") {
            REQUIRE(handle.state() == asset_state::QUEUED);
            handle.reset();
            CHECK(fixture.manager().cancel_load(test_id(1)));
            CHECK(fixture.manager().state_of(test_id(1)) == asset_state::UNLOADED);
            CHECK(fixture.manager().stats().pending == 0);
            CHECK(fixture.source->remove(test_id(1)));
            fixture.manager().flush();
            CHECK(fixture.manager().state_of(test_id(1)) == asset_state::UNLOADED);
            CHECK(fixture.manager().last_error(test_id(1)) == nullptr);
            CHECK(controls().loadCpuCalls.load() == 0);
            CHECK(fixture.manager().stats().failed == 0);
            fixture.add(test_id(1), "dependent", {test_id(2)});
        }
        SUBCASE("finalising: its dependency loads on and collect() unloads it") {
            fixture.manager().update();
            REQUIRE(handle.state() == asset_state::FINALISING);
            REQUIRE(fixture.manager().state_of(test_id(2)) == asset_state::QUEUED);
            handle.reset();
            CHECK(fixture.manager().cancel_load(test_id(1)));
            CHECK(fixture.manager().state_of(test_id(1)) == asset_state::UNLOADED);
            fixture.manager().flush();
            CHECK(fixture.manager().state_of(test_id(1)) == asset_state::UNLOADED);
            CHECK(fixture.manager().state_of(test_id(2)) == asset_state::LOADED);
            CHECK(controls().finaliseCalls.load() == 1);
            CHECK(events.count(asset_event_kind::LOADED) == 1);
            CHECK(fixture.manager().collect() == 1);
            CHECK(fixture.manager().state_of(test_id(2)) == asset_state::UNLOADED);
        }
        // Nothing of the given-up load is left behind: loading the asset again goes through the whole pipeline.
        asset_handle again = fixture.manager().load(test_id(1));
        fixture.manager().flush();
        CHECK(again.state() == asset_state::LOADED);
        CHECK(CONJURE_REQUIRE_NOT_NULL(again.get<test_asset>()).content == "dependent");
        CHECK(events.count(asset_event_kind::FAILED) == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("cancel_load - changes nothing for a load something waits for or a slot that is not in a first load") {
        load_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        fixture.add(test_id(1), "dependent", {test_id(2)});
        fixture.add(test_id(2), "dependency");
        asset_id cancelled = test_id(1);
        asset_state expected = asset_state::UNLOADED;
        asset_handle handle = {};

        SUBCASE("a queued load a handle waits for") {
            handle = fixture.manager().load(test_id(1));
            expected = asset_state::QUEUED;
        }
        SUBCASE("a queued dependency a dependent in FINALISING waits for") {
            handle = fixture.manager().load(test_id(1));
            fixture.manager().update();
            REQUIRE(handle.state() == asset_state::FINALISING);
            cancelled = test_id(2);
            expected = asset_state::QUEUED;
        }
        SUBCASE("a loaded asset nothing holds") {
            handle = fixture.manager().load(test_id(2));
            fixture.manager().flush();
            handle.reset();
            cancelled = test_id(2);
            expected = asset_state::LOADED;
        }
        SUBCASE("a reload nothing holds") {
            handle = fixture.manager().load(test_id(2));
            fixture.manager().flush();
            handle.reset();
            fixture.manager().reload(test_id(2));
            cancelled = test_id(2);
            expected = asset_state::RELOADING;
        }
        SUBCASE("a failed load nothing holds") {
            controls().failLoadCpu = true;
            handle = fixture.manager().load(test_id(2));
            fixture.manager().flush();
            controls().failLoadCpu = false;
            handle.reset();
            cancelled = test_id(2);
            expected = asset_state::FAILED;
        }
        SUBCASE("a bound slot that never loaded") {
            (void) fixture.manager().bind<test_asset>(test_id(2));
            cancelled = test_id(2);
            expected = asset_state::UNLOADED;
        }
        SUBCASE("an unknown uuid") {
            cancelled = test_id(99);
            expected = asset_state::UNLOADED;
        }
        SUBCASE("the null uuid") {
            cancelled = asset_id{};
            expected = asset_state::UNLOADED;
        }
        SUBCASE("a pinned slot whose queued load nothing holds") {
            fixture.manager().pin(test_id(2), true);
            (void) fixture.manager().load(test_id(2));
            cancelled = test_id(2);
            expected = asset_state::QUEUED;
        }
        SUBCASE("a load that shutdown() discarded stays UNLOADED") {
            (void) fixture.manager().load(test_id(2));
            REQUIRE(fixture.manager().state_of(test_id(2)) == asset_state::QUEUED);
            fixture.manager().shutdown();
            REQUIRE(fixture.manager().is_shut_down());
            // shutdown() already returned the slot to UNLOADED, so nothing is left in flight to give up.
            cancelled = test_id(2);
            expected = asset_state::UNLOADED;
        }
        CHECK_FALSE(fixture.manager().cancel_load(cancelled));
        CHECK(fixture.manager().state_of(cancelled) == expected);
        if (!fixture.manager().is_shut_down()) {
            fixture.manager().flush();
            if (expected == asset_state::QUEUED || expected == asset_state::RELOADING) {
                CHECK(fixture.manager().state_of(cancelled) == asset_state::LOADED);
            }
        }
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - code sweep FT10 a load given up while its job runs drops the job's result, and the "
              "asset leaving its source then logs nothing [parallel]") {
        parking_controls parking = {};
        load_fixture fixture(4);
        park_release release(parking);
        conjure::testing::log_capture logs = {};
        auto owned = std::make_unique<parking_source>(parking, park_point::CONTAINS);
        parking_source *source = owned.get();
        fixture.manager().swap_source(std::move(owned));
        source->inner().add(make_test_blob(test_id(1), "parked"));
        event_log events(fixture.manager());

        asset_handle handle = fixture.manager().load(test_id(1));
        // The job is held in contains(), which it asks before it reads the blob: it reads only after the case
        // gave the load up and decided what the source holds.
        parking.park = true;
        fixture.manager().update();
        REQUIRE(handle.state() == asset_state::LOADING);
        REQUIRE(spin_until([&parking]() {
            return parking.callsInProgress.load() != 0;
        }));
        handle.reset();
        CHECK(fixture.manager().cancel_load(test_id(1)));
        // The job still owns the slot: it stays LOADING until its completion drains.
        CHECK(fixture.manager().state_of(test_id(1)) == asset_state::LOADING);
        CHECK(fixture.manager().stats().jobsInFlight == 1);

        SUBCASE("the asset left its source before the job read it") {
            CHECK(source->inner().remove(test_id(1)));
            parking.park = false;
            fixture.manager().flush();
            CHECK(fixture.manager().state_of(test_id(1)) == asset_state::UNLOADED);
            CHECK(fixture.manager().last_error(test_id(1)) == nullptr);
            CHECK(fixture.manager().stats().failed == 0);
            CHECK(events.count(asset_event_kind::FAILED) == 0);
            CHECK_FALSE(logs.contains(core::log_level::ERR, "is not in any source"));
        }
        SUBCASE("the asset is still in its source") {
            parking.park = false;
            fixture.manager().flush();
            CHECK(fixture.manager().state_of(test_id(1)) == asset_state::UNLOADED);
            CHECK(controls().finaliseCalls.load() == 0);
            CHECK(events.count(asset_event_kind::LOADED) == 0);
            // Given up, not refused: a later load() starts a new job.
            asset_handle again = fixture.manager().load(test_id(1));
            fixture.manager().flush();
            CHECK(again.state() == asset_state::LOADED);
            CHECK(controls().loadCpuCalls.load() == 2);
        }
        SUBCASE("load() asks for the asset again before the job drained") {
            asset_handle again = fixture.manager().load(test_id(1));
            CHECK(again.state() == asset_state::LOADING);
            parking.park = false;
            fixture.manager().flush();
            CHECK(again.state() == asset_state::LOADED);
            CHECK(controls().loadCpuCalls.load() == 1);
            CHECK(events.count(asset_event_kind::LOADED) == 1);
        }
        SUBCASE("load_blocking() asks for the asset again before the job drained") {
            parking.park = false;
            const core::result<asset_handle> again = fixture.manager().load_blocking(test_id(1));
            CONJURE_REQUIRE_OK(again);
            CHECK(again.value().state() == asset_state::LOADED);
            CHECK(controls().loadCpuCalls.load() == 1);
        }
        CHECK(fixture.manager().stats().jobsInFlight == 0);
        CHECK(fixture.manager().stats().pending == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }
    TEST_CASE("asset_manager - a component release listener hears each release until it answers false (#395)") {
        load_fixture fixture = {};
        std::unique_ptr<asset_manager> manager = make_holding_manager(fixture);
        u32 calls = 0;
        bool listens = true;
        std::vector<u16> heard = {};
        component_release_reason why = component_release_reason::MODULE_CHANGE;
        manager->add_component_release_listener([&](std::span<const u16> ids, component_release_reason reason) {
            ++calls;
            heard.assign(ids.begin(), ids.end());
            why = reason;
            return listens;
        });

        const std::array<u16, 2> closing = {HELD_COMPONENT, static_cast<u16>(HELD_COMPONENT + 1)};
        (void) manager->release_component_values(closing, component_release_reason::SHUTDOWN);
        CHECK(calls == 1);
        CHECK(heard == std::vector<u16>(closing.begin(), closing.end()));
        CHECK(why == component_release_reason::SHUTDOWN);
        // No component, no release.
        (void) manager->release_component_values({}, component_release_reason::SHUTDOWN);
        CHECK(calls == 1);
        // It hears the next one, answers that it is done, and is not asked again.
        listens = false;
        (void) manager->release_component_values(closing, component_release_reason::SHUTDOWN);
        CHECK(calls == 2);
        (void) manager->release_component_values(closing, component_release_reason::SHUTDOWN);
        CHECK(calls == 2);
    }

    TEST_CASE("asset_manager - release_component_values restarts a first load waiting for finalise and reloads a "
              "loaded asset (before-U0 W1 S3)") {
        component_release_reason reason = component_release_reason::MODULE_CHANGE;
        SUBCASE("for a module change") {
            reason = component_release_reason::MODULE_CHANGE;
        }
        SUBCASE("at shutdown") {
            reason = component_release_reason::SHUTDOWN;
        }
        const bool decodeAgain = reason == component_release_reason::MODULE_CHANGE;
        CAPTURE(decodeAgain);
        conjure::testing::log_capture logs = {};
        load_fixture fixture = {};
        std::unique_ptr<asset_manager> manager = make_holding_manager(fixture);
        reset_holding_counters();

        // One update finalises the HIGH load; the LOW one waits for finalise with its load_cpu output.
        asset_handle first = manager->load(test_id(1), asset_load_priority::HIGH);
        asset_handle second = manager->load(test_id(2), asset_load_priority::LOW);
        manager->update();
        REQUIRE(first.state() == asset_state::LOADED);
        REQUIRE(second.state() == asset_state::FINALISING);

        const std::array<u16, 1> unrelated = {HELD_COMPONENT + 1};
        CHECK(manager->release_component_values(unrelated, reason) == 0);
        CHECK_FALSE(first.slot()->componentValuesStripped.load());
        CHECK(sHeldValuesDestroyed == 0);
        CHECK(first.state() == asset_state::LOADED);

        const std::array<u16, 1> held = {HELD_COMPONENT};
        CHECK(manager->release_component_values(held, reason) == 2);
        CHECK(sHeldValuesDestroyed == 2);
        CHECK(sHeldReleases[INTERMEDIATE_STAGE] == 1);
        CHECK(sHeldReleases[PUBLISHED_STAGE] == 1);
        // The output waiting for finalise was dropped: the first load goes back to its blob, out of the finalise list.
        CHECK(second.state() == asset_state::QUEUED);
        CHECK(first.slot()->componentValuesStripped.load() == decodeAgain);
        CHECK_FALSE(second.slot()->componentValuesStripped.load());
        const holding_asset &stripped = CONJURE_REQUIRE_NOT_NULL(first.get<holding_asset>());
        CHECK(stripped.held == nullptr);
        if (decodeAgain) {
            CHECK(first.state() == asset_state::RELOADING);
            CHECK(logs.count(core::log_level::WARN) == 2);
            CHECK(logs.contains(core::log_level::WARN, "decodes again"));
        } else {
            CHECK(first.state() == asset_state::LOADED);
            CHECK(logs.count(core::log_level::WARN) == 0);
        }

        manager->flush();
        CHECK(second.state() == asset_state::LOADED);
        const holding_asset &redecoded = CONJURE_REQUIRE_NOT_NULL(second.get<holding_asset>());
        CHECK(redecoded.content == "two");
        CHECK(redecoded.held != nullptr);
        CHECK(first.state() == asset_state::LOADED);
        const holding_asset &published = CONJURE_REQUIRE_NOT_NULL(first.get<holding_asset>());
        CHECK((published.held != nullptr) == decodeAgain);
        CHECK_FALSE(first.slot()->componentValuesStripped.load());
        // The dropped output was finalised never, the second load once; a module change reloads the first.
        CHECK(sHoldingLoads == (decodeAgain ? 4u : 3u));
        CHECK(sHoldingFinalises == (decodeAgain ? 3u : 2u));
        // Each released value died once, by the release; nothing destroyed it again.
        CHECK(sHeldValuesDestroyed == 2);
        CHECK(manager->stats().pending == 0);
        first.reset();
        second.reset();
        manager->shutdown();
    }

    TEST_CASE("asset_manager - withdrawing a stripped payload clears its mark after a failed reload") {
        conjure::testing::log_capture logs = {};
        load_fixture fixture = {};
        std::unique_ptr<asset_manager> manager = make_holding_manager(fixture);
        reset_holding_counters();
        asset_handle handle = manager->load(test_id(1));
        manager->flush();
        REQUIRE(handle.state() == asset_state::LOADED);
        const asset_slot &slot = CONJURE_REQUIRE_NOT_NULL(handle.slot());
        const std::array<u16, 1> held = {HELD_COMPONENT};
        CHECK(manager->release_component_values(held, component_release_reason::MODULE_CHANGE) == 1);
        manager->swap_source(nullptr);
        manager->flush();
        REQUIRE(manager->last_error(test_id(1)) != nullptr);
        CHECK(slot.componentValuesStripped.load());
        handle.reset();
        CHECK(manager->collect() == 1);
        CHECK(slot.state.load() == asset_state::UNLOADED);
        CHECK_FALSE(slot.componentValuesStripped.load());
        manager->shutdown();
    }

    TEST_CASE("asset_manager - a first load that release_component_values restarts at shutdown is discarded by "
              "shutdown() without decoding again (before-U0 W1 S3)") {
        // The engine's order: modules_subsystem releases with SHUTDOWN and nothing updates the manager or loads
        // blocking before the assets subsystem shuts it down. The restarted stage only waits in a queue, so
        // shutdown() drops it.
        conjure::testing::log_capture logs = {};
        load_fixture fixture = {};
        std::unique_ptr<asset_manager> manager = make_holding_manager(fixture);
        reset_holding_counters();
        asset_handle first = manager->load(test_id(1), asset_load_priority::HIGH);
        asset_handle second = manager->load(test_id(2), asset_load_priority::LOW);
        manager->update();
        REQUIRE(first.state() == asset_state::LOADED);
        REQUIRE(second.state() == asset_state::FINALISING);
        const u32 loadsBefore = sHoldingLoads;
        const u32 finalisesBefore = sHoldingFinalises;

        const std::array<u16, 1> held = {HELD_COMPONENT};
        CHECK(manager->release_component_values(held, component_release_reason::SHUTDOWN) == 2);
        CHECK(sHeldValuesDestroyed == 2);
        CHECK(second.state() == asset_state::QUEUED);
        CHECK(first.state() == asset_state::LOADED);

        manager->shutdown();
        CHECK(second.state() == asset_state::UNLOADED);
        CHECK(sHoldingLoads == loadsBefore);
        CHECK(sHoldingFinalises == finalisesBefore);
        CHECK(sHeldValuesDestroyed == 2);
        CHECK(manager->stats().jobsInFlight == 0);
        CHECK(manager->stats().pending == 0);
        CHECK(logs.count(core::log_level::WARN) == 0);
        first.reset();
        second.reset();
    }

    TEST_CASE("asset_manager - release_component_values restarts a reload waiting for finalise and reaches retired "
              "and fallback payloads (before-U0 W1 S3)") {
        conjure::testing::log_capture logs = {};
        load_fixture fixture = {};
        std::unique_ptr<asset_manager> manager = make_holding_manager(fixture);
        reset_holding_counters();
        asset_handle first = manager->load(test_id(1), asset_load_priority::HIGH);
        asset_handle second = manager->load(test_id(2), asset_load_priority::LOW);
        manager->flush();
        REQUIRE(first.state() == asset_state::LOADED);
        REQUIRE(second.state() == asset_state::LOADED);
        const holding_asset &fallback = CONJURE_REQUIRE_NOT_NULL(manager->fallback<holding_asset>());
        REQUIRE(fallback.held != nullptr);

        // Both reload; one update publishes the HIGH one (its old payload retires) and leaves the LOW one waiting for
        // finalise, its old payload still published.
        manager->reload(test_id(1));
        manager->reload(test_id(2));
        manager->update();
        REQUIRE(first.state() == asset_state::LOADED);
        REQUIRE(second.state() == asset_state::RELOADING);
        const u32 loadsBefore = sHoldingLoads;

        const std::array<u16, 1> held = {HELD_COMPONENT};
        CHECK(manager->release_component_values(held, component_release_reason::MODULE_CHANGE) == 2);
        // The second's waiting output and published payload, the first's published and retired payloads, the fallback.
        CHECK(sHeldValuesDestroyed == 5);
        CHECK(sHeldReleases[INTERMEDIATE_STAGE] == 1);
        CHECK(sHeldReleases[PUBLISHED_STAGE] == 4);
        CHECK(fallback.held == nullptr);
        CHECK(first.slot()->componentValuesStripped.load());
        CHECK(second.slot()->componentValuesStripped.load());
        // The second stays a reload with its old payload published; the first reloads.
        CHECK(second.state() == asset_state::RELOADING);
        CHECK(CONJURE_REQUIRE_NOT_NULL(second.get<holding_asset>()).held == nullptr);
        CHECK(first.state() == asset_state::RELOADING);
        CHECK(logs.count(core::log_level::WARN) == 2);

        manager->flush();
        CHECK(first.state() == asset_state::LOADED);
        CHECK(second.state() == asset_state::LOADED);
        CHECK(CONJURE_REQUIRE_NOT_NULL(first.get<holding_asset>()).held != nullptr);
        const holding_asset &reloaded = CONJURE_REQUIRE_NOT_NULL(second.get<holding_asset>());
        CHECK(reloaded.held != nullptr);
        CHECK(reloaded.content == "two");
        CHECK_FALSE(first.slot()->componentValuesStripped.load());
        CHECK_FALSE(second.slot()->componentValuesStripped.load());
        CHECK(sHoldingLoads == loadsBefore + 2);
        CHECK(sHeldValuesDestroyed == 5);
        first.reset();
        second.reset();
        manager->shutdown();
    }
}
