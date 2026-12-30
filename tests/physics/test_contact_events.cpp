#include "conjure/testing/approx.h"
#include "conjure/testing/assert_capture.h"
#include "conjure/testing/doctest.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/spin.h"
#include "physics_test_fixture.h"

#include "conjure/core/jobs/dedicated_thread.h"
#include "conjure/core/jobs/job_handle.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/math/transform.h"
#include "conjure/core/result.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/world.h"
#include "conjure/physics/components.h"
#include "conjure/physics/contact_events.h"
#include "conjure/physics/physics_world.h"
#include "conjure/scene/components.h"
#include "physics/contact_collector.h"
#include "physics/jolt_job_system.h"
#include "physics/jolt_runtime.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <stop_token>
#include <tuple>
#include <utility>
#include <vector>

using namespace conjure;
using namespace physics_test;

namespace {

    /// <summary>
    /// Settings without sleeping so counting tests see a STAY every step.
    /// </summary>
    [[nodiscard]] physics::physics_settings awake_settings() {
        physics::physics_settings settings = test_settings();
        settings.allowSleeping = false;
        return settings;
    }

    [[nodiscard]] u32 count_kind(std::span<const physics::contact_event> events, physics::contact_kind kind) {
        u32 count = 0;
        for (const physics::contact_event &event : events) {
            if (event.kind == kind) {
                ++count;
            }
        }
        return count;
    }

    /// <summary>
    /// Settings under which a resting body falls asleep within a quarter of a second.
    /// </summary>
    [[nodiscard]] physics::physics_settings drowsy_settings() {
        physics::physics_settings settings = test_settings();
        settings.timeBeforeSleepSeconds = 0.2f;
        return settings;
    }

    /// <summary>
    /// A unit box created asleep, by default resting on the ground at the origin.
    /// </summary>
    [[nodiscard]] ecs::entity spawn_sleeping_box(
      physics_fixture &fixture,
      const math::vec3 &position = math::vec3(0.0f, 0.5f, 0.0f)
    ) {
        const ecs::entity box = fixture.create_at(position);
        physics::rigid_body body = {};
        body.flags = physics::rigid_body_flags::ALLOW_SLEEPING | physics::rigid_body_flags::START_ASLEEP;
        CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(box, body));
        CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(box));
        return box;
    }

    /// <summary>
    /// Follows every body pair through the events of each step and checks their order as it reads them: an
    /// ENTER only for a pair that is not open, a STAY or an EXIT only for one that is.
    /// </summary>
    struct pair_ledger {
        struct entry {
            bool open = false;
            u32 enters = 0;
            u32 exits = 0;
        };

        std::map<std::pair<u64, u64>, entry> pairs = {};

        void read(std::span<const physics::contact_event> events) {
            for (const physics::contact_event &event : events) {
                const std::pair<u64, u64> key = std::minmax(event.a.to_u64(), event.b.to_u64());
                entry &pair = pairs[key];
                CAPTURE(key.first);
                CAPTURE(key.second);
                CAPTURE(physics::to_string(event.kind));
                switch (event.kind) {
                    case physics::contact_kind::ENTER:
                    case physics::contact_kind::TRIGGER_ENTER:
                        CHECK_FALSE(pair.open);
                        pair.open = true;
                        ++pair.enters;
                        break;
                    case physics::contact_kind::STAY:
                        CHECK(pair.open);
                        break;
                    case physics::contact_kind::EXIT:
                    case physics::contact_kind::TRIGGER_EXIT:
                        CHECK(pair.open);
                        pair.open = false;
                        ++pair.exits;
                        break;
                }
            }
        }

        [[nodiscard]] u32 open_count() const {
            u32 count = 0;
            for (const auto &pair : pairs) {
                count += pair.second.open ? 1u : 0u;
            }
            return count;
        }

        /// <summary>
        /// The one pair the entity is part of (the scenes here give every box one partner), or a blank entry.
        /// </summary>
        [[nodiscard]] entry of(ecs::entity body) const {
            for (const auto &pair : pairs) {
                if (pair.first.first == body.to_u64() || pair.first.second == body.to_u64()) {
                    return pair.second;
                }
            }
            return {};
        }
    };

    /// <summary>
    /// Writes the height of a box into its local_transform: the next push teleports the body.
    /// </summary>
    void move_to_height(physics_fixture &fixture, ecs::entity box, f32 height) {
        scene::local_transform *local = fixture.world.get<scene::local_transform>(box);
        REQUIRE(local != nullptr);
        local->position.y = height;
    }
}

TEST_SUITE("physics/contact_events") {

    TEST_CASE("contact_collector - ended pairs retain both generations independently of the event budget") {
        physics::contact_collector collector = {};
        collector.init(1, 1, false, 3);
        const JPH::BodyID first(1, 2);
        const JPH::BodyID next(1, 3);
        const JPH::BodyID other(4, 5);
        collector.OnContactRemoved({next, {}, other, {}});
        collector.OnContactRemoved({first, {}, other, {}});
        collector.OnContactRemoved({first, {}, other, {}});
        const std::span<const u64> pairs = collector.take_removed_pairs();
        REQUIRE(pairs.size() == 2);
        CHECK(static_cast<u32>(pairs[0] >> 32) == first.GetIndexAndSequenceNumber());
        CHECK(static_cast<u32>(pairs[1] >> 32) == next.GetIndexAndSequenceNumber());
        CHECK(static_cast<u32>(pairs[0]) == other.GetIndexAndSequenceNumber());
        CHECK(static_cast<u32>(pairs[1]) == other.GetIndexAndSequenceNumber());
        CHECK(collector.budget_drop_count() == 2);
        CHECK(collector.buffer(0).size() == 1);
        CHECK(collector.take_removed_pairs().empty());
    }

    TEST_CASE("contact_collector - an incomplete batch of ended pairs wakes nobody in any job order") {
        testing::log_capture logs = {};
        for_each_job_mode([&](core::jobs::job_system &jobs) {
            physics::contact_collector collector = {};
            collector.init(jobs.parallel_slot_count(32, 1), 32, false, 31);
            jobs.parallel_for_slots(32, 1, [&](usize begin, usize end, u32) {
                for (usize index = begin; index < end; ++index) {
                    const u32 body = static_cast<u32>(index);
                    collector.OnContactRemoved({JPH::BodyID(body), {}, JPH::BodyID(body + 100), {}});
                }
            });
            CHECK(warnings_with(logs, "ended contacts") == 0);
            CHECK(collector.take_removed_pairs().empty());
            CHECK(warnings_with(logs, "32 ended contacts") == 1);
            CHECK(collector.budget_drop_count() == 0);
            std::vector<physics::raw_contact> events = {};
            collector.merge_into(events);
            CHECK(events.size() == 32);
            collector.OnContactRemoved({JPH::BodyID(1), {}, JPH::BodyID(2), {}});
            CHECK(collector.take_removed_pairs().size() == 1);
            CHECK(warnings_with(logs, "ended contacts") == 1);
        });
    }

    TEST_CASE("contact_kind - to_string names every kind") {
        CHECK(physics::to_string(physics::contact_kind::ENTER) == "ENTER");
        CHECK(physics::to_string(physics::contact_kind::STAY) == "STAY");
        CHECK(physics::to_string(physics::contact_kind::EXIT) == "EXIT");
        CHECK(physics::to_string(physics::contact_kind::TRIGGER_ENTER) == "TRIGGER_ENTER");
        CHECK(physics::to_string(physics::contact_kind::TRIGGER_EXIT) == "TRIGGER_EXIT");
        CHECK(physics::to_string(static_cast<physics::contact_kind>(42)) == "UNKNOWN");
        static_assert(sizeof(physics::contact_event) == 56);
        const physics::contact_event event = {};
        CHECK(event.kind == physics::contact_kind::ENTER);
        CHECK(event.impulse == 0.0f);
        CHECK(event.a.is_null());
    }

    TEST_CASE("contact_events - a box dropped on the ground reports one ENTER then one STAY per step then one EXIT") {
        for_each_job_mode([](core::jobs::job_system &jobs) {
            physics_fixture fixture(jobs, awake_settings());
            const ecs::entity ground = fixture.spawn_ground();
            const ecs::entity box = fixture.spawn_box(math::vec3(0.0f, 1.0f, 0.0f));
            u32 enters = 0;
            u32 stays = 0;
            u32 exits = 0;
            u32 firstEnterStep = 0;
            for (u32 step = 0; step < 90; ++step) {
                fixture.run_step();
                const std::span<const physics::contact_event> events = fixture.physics.contact_events();
                CHECK(events.size() <= 1);
                for (const physics::contact_event &event : events) {
                    CHECK(involves(event, ground, box));
                    CHECK(event.a == ground);   // the ground was created first and has the lower body id
                    CHECK(event.b == box);
                    if (event.kind == physics::contact_kind::ENTER) {
                        ++enters;
                        firstEnterStep = step;
                        CHECK(event.contactCount > 0);
                        CHECK(event.normal.y > 0.9f);
                        CHECK(event.point.y == doctest::Approx(0.0f).epsilon(0.05));
                    } else if (event.kind == physics::contact_kind::STAY) {
                        ++stays;
                    } else {
                        ++exits;
                    }
                }
            }
            CHECK(enters == 1);
            CHECK(exits == 0);
            CHECK(stays == 89 - firstEnterStep);

            // An impulse lifts the box off the ground: exactly one EXIT.
            CONJURE_REQUIRE_OK(fixture.physics.add_impulse(box, math::vec3(0.0f, 8.0f, 0.0f)));
            u32 exitsAfter = 0;
            for (u32 step = 0; step < 20; ++step) {
                fixture.run_step();
                exitsAfter += count_kind(fixture.physics.contact_events(), physics::contact_kind::EXIT);
            }
            CHECK(exitsAfter == 1);
            CHECK(fixture.position_of(box).y > 0.6f);
        });
    }

    TEST_CASE("regression - #298 a Jolt job on an outside waiter records a separate contact [parallel]") {
        physics::jolt_runtime::guard runtime = {};
        core::jobs::job_system jobs = {};
        CONJURE_REQUIRE_OK(jobs.start({.workerCount = 1}));
        physics::jolt_job_system bridge = {};
        bridge.init(8, 1, jobs);
        physics::contact_collector collector = {};
        REQUIRE(bridge.contact_slot_count() == 2);
        collector.init(bridge.contact_slot_count(), 2, false);

        // The worker cannot run the helper range. The caller stays in the step until the Jolt
        // job runs, so only the unrelated wait can pick it up.
        std::atomic<bool> parked = false;
        std::atomic<bool> release = false;
        const core::jobs::job_handle blocker = jobs.schedule([&] {
            parked.store(true);
            release.wait(false);
        });
        if (!testing::spin_until_polls([&] { return parked.load(); })) {
            release.store(true);
            release.notify_one();
            jobs.wait(blocker);
            jobs.stop();
            FAIL("Worker did not enter the blocker");
        }
        core::jobs::dedicated_thread waiter("contact-waiter", [&](std::stop_token) { jobs.wait(blocker); });
        std::atomic<bool> completed = false;
        bool joined = false;
        bool outside = false;
        u32 helperSlot = 0;
        bridge.run_parallel([&] {
            // Record before enqueueing. Even if both callbacks address the same buffer, the
            // queue lock orders their writes and the regression fails without a data race.
            collector.OnContactRemoved({JPH::BodyID(1), {}, JPH::BodyID(2), {}});
            static_cast<void>(bridge.CreateJob("contact", JPH::Color::sBlue, [&] {
                outside = core::jobs::job_system::current() == nullptr;
                helperSlot = core::jobs::job_system::current_parallel_slot();
                collector.OnContactRemoved({JPH::BodyID(3), {}, JPH::BodyID(4), {}});
                completed.store(true);
            }));
            joined = testing::spin_until_polls([&] { return completed.load(); });
        });
        release.store(true);
        release.notify_one();
        waiter.join();
        jobs.wait(blocker);
        jobs.stop();

        CHECK(joined);
        CHECK(outside);
        CHECK(helperSlot == 1);
        CHECK(collector.budget_drop_count() == 0);
        CHECK(collector.slot_drop_count() == 0);
        REQUIRE(collector.buffer(0).size() == 1);
        REQUIRE(collector.buffer(1).size() == 1);
        CHECK(collector.buffer(0).front().bodyA == 1);
        CHECK(collector.buffer(0).front().bodyB == 2);
        CHECK(collector.buffer(1).front().bodyA == 3);
        CHECK(collector.buffer(1).front().bodyB == 4);
    }

    TEST_CASE("jolt_job_system - using the bridge before init asserts and does no work") {
        physics::jolt_runtime::guard runtime = {};
        physics::jolt_job_system bridge = {};
        testing::expect_assert guard = {};
        CHECK(bridge.helper_count() == 0);
        REQUIRE(guard.count() == 1);
        CHECK(guard.last_message() == "physics_world must call init before helper_count");
        CHECK(bridge.contact_slot_count() == 0);
        REQUIRE(guard.count() == 2);
        CHECK(guard.last_message() == "physics_world must call init before contact_slot_count");
        bool ran = false;
        bridge.run_parallel([&] { ran = true; });
        CHECK(guard.count() == 3);
        CHECK(guard.last_message() == "physics_world must call init before run_parallel");
        CHECK_FALSE(ran);
    }

    TEST_CASE("contact_collector - a missing slot asserts and drops the record safely") {
        physics::contact_collector collector = {};
        collector.init(0, 1, false);
        testing::log_capture logs = {};
        logs.allow_errors();
        {
            testing::expect_assert guard = {};
            collector.OnContactRemoved({JPH::BodyID(1), {}, JPH::BodyID(2), {}});
            CHECK(guard.count() == testing::expected_asserts(1));
        }
        CHECK(collector.budget_drop_count() == 0);
        CHECK(collector.slot_drop_count() == 1);
        CHECK(logs.count(core::log_level::ERR) == 0);
        collector.clear();
        CHECK(collector.slot_drop_count() == 0);
        CHECK(logs.count(core::log_level::ERR) == 1);
        CHECK(logs.contains(core::log_level::ERR, "slot 0 outside [0, 0)"));
        CHECK_FALSE(logs.contains("maxContactEventsPerStep"));
        collector.clear();
        CHECK(logs.count(core::log_level::ERR) == 1);
    }

    TEST_CASE("contact_collector - slot drops leave the budget available and report the original range once") {
        physics::contact_collector collector = {};
        collector.init(0, 1, false);
        testing::log_capture logs = {};
        logs.allow_errors();
        const JPH::SubShapeIDPair pair(JPH::BodyID(1), {}, JPH::BodyID(2), {});
        {
            testing::expect_assert guard = {};
            collector.OnContactRemoved(pair);
            collector.OnContactRemoved(pair);
            CHECK(guard.count() == testing::expected_asserts(2));
        }
        collector.ensure_slots(1);
        collector.OnContactRemoved(pair);
        CHECK(collector.buffer(0).size() == 1);
        CHECK(collector.budget_drop_count() == 0);
        collector.OnContactRemoved(pair);
        CHECK(collector.budget_drop_count() == 1);
        CHECK(collector.slot_drop_count() == 2);
        collector.clear();
        CHECK(collector.budget_drop_count() == 0);
        CHECK(collector.slot_drop_count() == 0);
        CHECK(logs.count(core::log_level::ERR) == 1);
        CHECK(logs.contains(core::log_level::ERR, "slot 0 outside [0, 0), total drops 2"));
    }

    TEST_CASE("contact_collector - repeated slot errors are rate limited without losing drop counts") {
        physics::contact_collector collector = {};
        collector.init(0, 1, false);
        testing::log_capture logs = {};
        logs.allow_errors();
        testing::expect_assert guard = {};
        const JPH::SubShapeIDPair pair(JPH::BodyID(1), {}, JPH::BodyID(2), {});
        for (u32 step = 1; step <= 1024; ++step) {
            collector.OnContactRemoved(pair);
            REQUIRE(collector.slot_drop_count() == 1);
            REQUIRE(collector.budget_drop_count() == 0);
            collector.clear();
            REQUIRE(collector.slot_drop_count() == 0);
            if (step == 8 || step == 9 || step == 1023) {
                CHECK(logs.count(core::log_level::ERR) == 8);
            }
        }
        CHECK(guard.count() == testing::expected_asserts(1024));
        CHECK(logs.count(core::log_level::ERR) == 9);
    }

    TEST_CASE("regression - #298 inline physics inside slot one keeps its contact [parallel]") {
        // The inline step must enter slot zero even when its caller already owns another slot.
        ecs::component_registry registry = {};
        register_physics_test_components(registry);
        ecs::entity ground = {};
        ecs::entity box = {};
        std::vector<physics::contact_event> events = {};
        u32 dropped = 0;

        // Both worlds belong to the worker. Propagate setup errors so all assertions run after the join.
        const auto runStep = [&]() -> core::status {
            core::jobs::job_system inlineJobs = {};
            ecs::world world(registry);
            physics::physics_world simulation(awake_settings(), inlineJobs);
            CONJURE_TRY(simulation.attach(world));
            CONJURE_TRY_ASSIGN(ground, world.create_entity());
            CONJURE_TRY(world.add<scene::local_transform>(ground, at(math::vec3(0.0f, -0.5f, 0.0f))));
            CONJURE_TRY(world.add<physics::box_collider>(ground));
            CONJURE_TRY_ASSIGN(box, world.create_entity());
            CONJURE_TRY(world.add<scene::local_transform>(box, at(math::vec3(0.0f, 0.49f, 0.0f))));
            CONJURE_TRY(world.add<physics::rigid_body>(box));
            CONJURE_TRY(world.add<physics::box_collider>(box));

            simulation.push_transforms(STEP);
            simulation.step(STEP);
            simulation.pull_transforms();
            simulation.collect_contact_events();
            const auto contacts = simulation.contact_events();
            events.assign(contacts.begin(), contacts.end());
            dropped = simulation.stats().droppedContactEvents;
            return simulation.validate();
        };

        core::jobs::job_system outerJobs = {};
        CONJURE_REQUIRE_OK(outerJobs.start({.workerCount = 1}));
        u32 workerIndex = 0;
        core::status result = {};
        u32 outerSlot = 0;
        bool joined = false;
        std::atomic<bool> completed = false;
        testing::expect_assert guard = {};
        outerJobs.parallel_for_slots(2, 1, [&](usize begin, usize, u32 slot) {
            if (begin == 0) {
                joined = testing::spin_until_polls([&] { return completed.load(); });
                return;
            }
            outerSlot = slot;
            workerIndex = core::jobs::job_system::thread_index();
            result = runStep();
            completed.store(true);
        });
        outerJobs.stop();

        CHECK(joined);
        CHECK(workerIndex == 1);
        CHECK(outerSlot == 1);
        CHECK(guard.count() == 0);
        CONJURE_REQUIRE_OK(result);
        CHECK(dropped == 0);
        REQUIRE(events.size() == 1);
        CHECK(events.front().kind == physics::contact_kind::ENTER);
        CHECK(involves(events.front(), ground, box));
        CHECK(events.front().contactCount > 0);
    }

    TEST_CASE("contact_events - 50 boxes landing in one step are sorted by body id pair and unique per pair and kind") {
        for_each_job_mode([](core::jobs::job_system &jobs) {
            physics_fixture fixture(jobs, awake_settings());
            const ecs::entity ground = fixture.spawn_ground();
            std::vector<ecs::entity> boxes = {};
            for (u32 index = 0; index < 50; ++index) {
                boxes.push_back(fixture.spawn_box(math::vec3(static_cast<f32>(index) * 1.5f - 37.0f, 0.55f, 0.0f)));
            }
            // 5 cm of fall takes six steps; by twelve every box rests (STAY) and no box touches another.
            fixture.run_steps(12);
            const std::span<const physics::contact_event> events = fixture.physics.contact_events();
            CHECK(events.size() == 50);

            // Sorted by (bodyIdA, bodyIdB): body ids are assigned in creation order, so the entity
            // creation order of the boxes is the event order; the ground (first body) is always a.
            std::vector<physics::contact_event> sorted(events.begin(), events.end());
            std::stable_sort(sorted.begin(), sorted.end(), [&](
              const physics::contact_event &left,
              const physics::contact_event &right
            ) {
                const auto rank = [&](ecs::entity entity) {
                    return static_cast<u32>(std::find(boxes.begin(), boxes.end(), entity) - boxes.begin());
                };
                return std::tuple(
                  rank(left.b),
                  static_cast<u8>(left.kind)
                ) < std::tuple(rank(right.b), static_cast<u8>(right.kind));
            });
            CHECK(std::memcmp(sorted.data(), events.data(), events.size_bytes()) == 0);
            std::set<std::tuple<u32, u32, u8>> seen = {};
            for (const physics::contact_event &event : events) {
                CHECK(event.a == ground);
                CHECK(std::find(boxes.begin(), boxes.end(), event.b) != boxes.end());
                CHECK(seen.insert(std::tuple(event.a.index, event.b.index, static_cast<u8>(event.kind))).second);
            }
        });
    }

    TEST_CASE("contact_events - a trigger reports TRIGGER_ENTER once nothing while inside and TRIGGER_EXIT once") {
        for_each_job_mode([](core::jobs::job_system &jobs) {
            physics_fixture fixture(jobs, awake_settings());
            const ecs::entity trigger = fixture.create_at(math::vec3(0.0f, 5.0f, 0.0f));
            physics::rigid_body triggerBody = {};
            triggerBody.motionType = physics::motion_type::STATIC;
            CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(trigger, triggerBody));
            physics::box_collider volume = {};
            volume.halfExtents = math::vec3(2.0f, 1.0f, 2.0f);
            volume.isTrigger = true;
            CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(trigger, volume));
            const ecs::entity sphere = fixture.spawn_sphere(math::vec3(0.0f, 9.0f, 0.0f), 0.25f);

            u32 enters = 0;
            u32 exits = 0;
            u32 others = 0;
            for (u32 step = 0; step < 150; ++step) {
                fixture.run_step();
                for (const physics::contact_event &event : fixture.physics.contact_events()) {
                    CHECK(involves(event, trigger, sphere));
                    if (event.kind == physics::contact_kind::TRIGGER_ENTER) {
                        ++enters;
                        CHECK(event.impulse == 0.0f);
                    } else if (event.kind == physics::contact_kind::TRIGGER_EXIT) {
                        ++exits;
                    } else {
                        ++others;
                    }
                }
            }
            CHECK(enters == 1);
            CHECK(exits == 1);
            CHECK(others == 0);
            CHECK(fixture.position_of(sphere).y < 3.0f);
        });
    }

    TEST_CASE("contact_events - destroying an entity in contact produces EXIT the next step and nothing after") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs, awake_settings());
        const ecs::entity ground = fixture.spawn_ground();
        const ecs::entity box = fixture.spawn_box(math::vec3(0.0f, 0.5f, 0.0f));
        fixture.run_steps(30);
        REQUIRE(count_kind(fixture.physics.contact_events(), physics::contact_kind::STAY) == 1);

        CONJURE_REQUIRE_OK(fixture.world.destroy_entity(box));
        // The exit is synthesised at destruction and reported by the next collect.
        fixture.run_step();
        const std::span<const physics::contact_event> events = fixture.physics.contact_events();
        REQUIRE(events.size() == 1);
        CHECK(events[0].kind == physics::contact_kind::EXIT);
        CHECK(events[0].a == ground);
        CHECK(events[0].b == box);
        CHECK_FALSE(fixture.world.is_alive(events[0].b));
        CHECK(events[0].point == math::vec3(0.0f));
        fixture.run_steps(5);
        CHECK(fixture.physics.contact_events().empty());
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("contact_events - impulse is estimated on ENTER when enabled and zero otherwise") {
        physics::physics_settings estimating = awake_settings();
        physics::physics_settings silent = awake_settings();
        silent.estimateContactImpulses = false;
        core::jobs::job_system jobs = {};
        for (const bool estimate : {true, false}) {
            CAPTURE(estimate);
            physics_fixture fixture(jobs, estimate ? estimating : silent);
            (void)fixture.spawn_ground();
            (void)fixture.spawn_box(math::vec3(0.0f, 3.0f, 0.0f));
            f32 enterImpulse = -1.0f;
            for (u32 step = 0; step < 90 && enterImpulse < 0.0f; ++step) {
                fixture.run_step();
                for (const physics::contact_event &event : fixture.physics.contact_events()) {
                    if (event.kind == physics::contact_kind::ENTER) {
                        enterImpulse = event.impulse;
                    }
                }
            }
            REQUIRE(enterImpulse >= 0.0f);
            if (estimate) {
                CHECK(enterImpulse > 0.5f);
            } else {
                CHECK(enterImpulse == 0.0f);
            }
        }
    }

    TEST_CASE("contact_events - the span is empty after the next push_transforms") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs, awake_settings());
        (void)fixture.spawn_ground();
        (void)fixture.spawn_box(math::vec3(0.0f, 0.5f, 0.0f));
        fixture.run_steps(5);
        REQUIRE_FALSE(fixture.physics.contact_events().empty());
        fixture.physics.push_transforms(STEP);
        CHECK(fixture.physics.contact_events().empty());
        fixture.physics.step(STEP);
        CHECK(fixture.physics.contact_events().empty());
        fixture.physics.pull_transforms();
        fixture.physics.collect_contact_events();
        CHECK_FALSE(fixture.physics.contact_events().empty());
    }

    TEST_CASE("contact_events - a buffer of four drops and counts the overflow") {
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = awake_settings();
        settings.maxContactEventsPerStep = 4;
        physics_fixture fixture(jobs, settings);
        (void)fixture.spawn_ground();
        for (u32 index = 0; index < 10; ++index) {
            (void)fixture.spawn_box(math::vec3(static_cast<f32>(index) * 1.5f, 0.5f, 0.0f));
        }
        testing::log_capture logs = {};
        fixture.run_steps(5);
        CHECK(fixture.physics.contact_events().size() <= 4);
        CHECK(fixture.physics.stats().droppedContactEvents > 0);
        CHECK(logs.count(core::log_level::WARN) > 0);
        CHECK(logs.contains(core::log_level::WARN, "maxContactEventsPerStep"));
    }

    TEST_CASE("contact_events - a kinematic trigger plate swept through a static box reports one enter and one exit") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs, awake_settings());
        // A static trigger never reports static geometry; a kinematic one does (mCollideKinematicVsNonDynamic),
        // so the sweeping plate reports the wall it passes through.
        const ecs::entity wall = fixture.spawn_box(math::vec3(0.0f, 0.0f, 0.0f), physics::motion_type::STATIC);
        const ecs::entity plate = fixture.create_at(math::vec3(-5.0f, 0.0f, 0.0f));
        physics::rigid_body plateBody = {};
        plateBody.motionType = physics::motion_type::KINEMATIC;
        plateBody.flags = physics::rigid_body_flags::KINEMATIC_MOVES_WITH_TRANSFORM;
        CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(plate, plateBody));
        physics::box_collider volume = {};
        volume.halfExtents = math::vec3(0.5f, 2.0f, 2.0f);
        volume.isTrigger = true;
        CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(plate, volume));
        fixture.run_step();

        u32 enters = 0;
        u32 exits = 0;
        u32 others = 0;
        for (u32 step = 0; step < 100; ++step) {
            scene::local_transform *local = fixture.world.get<scene::local_transform>(plate);
            REQUIRE(local != nullptr);
            local->position.x += 0.1f;
            fixture.run_step();
            for (const physics::contact_event &event : fixture.physics.contact_events()) {
                CHECK(involves(event, wall, plate));
                if (event.kind == physics::contact_kind::TRIGGER_ENTER) {
                    ++enters;
                } else if (event.kind == physics::contact_kind::TRIGGER_EXIT) {
                    ++exits;
                } else {
                    ++others;
                }
            }
        }
        CHECK(enters == 1);
        CHECK(exits == 1);
        CHECK(others == 0);
        CHECK(fixture.position_of(plate).x == doctest::Approx(5.0f).epsilon(0.01));
        // The wall never moved: a sensor has no response.
        CHECK(fixture.position_of(wall) == math::vec3(0.0f));
    }

    TEST_CASE("contact_events - destroying a body inside a trigger reports TRIGGER_EXIT the next step") {
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = awake_settings();
        settings.gravity = math::vec3(0.0f);
        physics_fixture fixture(jobs, settings);
        const ecs::entity trigger = fixture.create_at(math::vec3(0.0f, 5.0f, 0.0f));
        physics::rigid_body triggerBody = {};
        triggerBody.motionType = physics::motion_type::STATIC;
        CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(trigger, triggerBody));
        physics::box_collider volume = {};
        volume.halfExtents = math::vec3(2.0f);
        volume.isTrigger = true;
        CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(trigger, volume));
        const ecs::entity sphere = fixture.spawn_sphere(math::vec3(0.0f, 5.0f, 0.0f), 0.25f);
        fixture.run_steps(5);
        REQUIRE(count_kind(fixture.physics.contact_events(), physics::contact_kind::TRIGGER_EXIT) == 0);

        CONJURE_REQUIRE_OK(fixture.world.destroy_entity(sphere));
        fixture.run_step();
        const std::span<const physics::contact_event> events = fixture.physics.contact_events();
        REQUIRE(events.size() == 1);
        CHECK(events[0].kind == physics::contact_kind::TRIGGER_EXIT);
        CHECK(events[0].a == trigger);
        CHECK(events[0].b == sphere);
        CHECK_FALSE(fixture.world.is_alive(events[0].b));
        fixture.run_steps(3);
        CHECK(fixture.physics.contact_events().empty());
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("regression - review 6 adding a collider to an implicit static floor keeps its body and contacts") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs, awake_settings());
        // A floor made of a collider alone (no rigid_body) is an implicit static body.
        const ecs::entity floor = fixture.create_at(math::vec3(0.0f, -0.5f, 0.0f));
        physics::box_collider slab = {};
        slab.halfExtents = math::vec3(10.0f, 0.5f, 10.0f);
        CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(floor, slab));
        const ecs::entity box = fixture.spawn_box(math::vec3(0.0f, 0.5f, 0.0f));
        fixture.run_steps(30);
        REQUIRE(count_kind(fixture.physics.contact_events(), physics::contact_kind::STAY) == 1);

        // A second collider far from the box rebuilds the floor's shape in place: no new body, so no
        // EXIT / ENTER pair for the box resting on it.
        physics::sphere_collider bump = {};
        bump.offset = math::vec3(8.0f, 1.0f, 8.0f);
        CONJURE_REQUIRE_OK(fixture.world.add<physics::sphere_collider>(floor, bump));
        u32 enters = 0;
        u32 exits = 0;
        u32 stays = 0;
        for (u32 step = 0; step < 5; ++step) {
            fixture.run_step();
            enters += count_kind(fixture.physics.contact_events(), physics::contact_kind::ENTER);
            exits += count_kind(fixture.physics.contact_events(), physics::contact_kind::EXIT);
            stays += count_kind(fixture.physics.contact_events(), physics::contact_kind::STAY);
        }
        CHECK(enters == 0);
        CHECK(exits == 0);
        CHECK(stays == 5);
        CHECK(fixture.physics.has_body(floor));
        CHECK(fixture.physics.body_count() == 2);
        std::array<ecs::entity, 2> out = {};
        CHECK(fixture.physics.overlap_sphere(math::vec3(8.0f, 0.5f, 8.0f), 0.1f, out) == 1);
        CHECK(out[0] == floor);
        CHECK(fixture.position_of(box).y == doctest::Approx(0.5f).epsilon(0.02));
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("contact_events - a step past maxContactConstraints counts an update error and warns") {
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = awake_settings();
        settings.maxContactConstraints = 4;   // the smallest Jolt accepts
        physics_fixture fixture(jobs, settings);
        (void)fixture.spawn_ground();
        for (u32 index = 0; index < 8; ++index) {
            (void)fixture.spawn_box(math::vec3(static_cast<f32>(index) * 2.0f, 0.5f, 0.0f));
        }
        testing::log_capture logs = {};
        // Jolt asserts on every update error in assert builds (the hook logs an ERROR and asserts);
        // the world still degrades as designed: the error is counted, the WARN names the cache.
        logs.allow_errors();
        {
            testing::expect_assert joltAsserts = {};
            fixture.run_steps(10);
            CHECK(joltAsserts.count() == 10 * ASSERTS_PER_VIOLATION);
        }
        CHECK(fixture.physics.stats().updateErrors == 10);
        CHECK(logs.count(core::log_level::WARN) > 0);
        CHECK(logs.contains(core::log_level::WARN, "PhysicsSystem::Update reported"));
        CHECK(logs.contains(core::log_level::WARN, "Full"));
        // The simulation goes on and the world stays consistent.
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("ignore_collision - unrelated sleeping children stay asleep without new contacts") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs, drowsy_settings());
        const auto props = f.create_at(math::vec3(0.0f));
        (void)f.spawn_ground();
        const auto crate = f.spawn_box(math::vec3(0.0f, 0.5f, 0.0f));
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(crate, scene::parent{props}));
        const auto left = f.spawn_box(math::vec3(-4.0f, 0.5f, 0.0f), physics::motion_type::STATIC);
        const auto right = f.spawn_box(math::vec3(4.0f, 0.5f, 0.0f), physics::motion_type::STATIC);
        f.run_steps(120);
        REQUIRE(f.physics.is_sleeping(crate));
        REQUIRE(f.physics.ignore_collision(left, right));
        f.run_step();
        CHECK(f.physics.is_sleeping(crate));
        CHECK(f.physics.contact_events().empty());
        const auto added = spawn_sleeping_box(f, math::vec3(0.0f, 4.0f, 0.0f));
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(added, scene::parent{props}));
        f.run_step();
        CHECK(f.physics.is_sleeping(added));
        CHECK(f.physics.is_sleeping(crate));
        CHECK(f.physics.contact_events().empty());
    }

    TEST_CASE("ignore_collision - adding and removing a child updates both ignored folders") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto a = f.create_at(math::vec3(0.0f));
        const auto b = f.create_at(math::vec3(0.0f));
        const auto sensor = f.spawn_static_trigger(math::vec3(0.0f), math::vec3(1.0f));
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(sensor, scene::parent{a}));
        const auto actor = f.spawn_box(math::vec3(0.0f));
        CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(actor)).gravityFactor = 0.0f;
        REQUIRE(f.physics.ignore_collision(a, b));
        f.run_steps(4);
        REQUIRE(f.physics.trigger_stays().size() == 1);
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(actor, scene::parent{b}));
        f.run_steps(3);
        CHECK(f.physics.trigger_stays().empty());
        CONJURE_REQUIRE_OK(f.world.remove<scene::parent>(actor));
        f.run_steps(3);
        CHECK(f.physics.trigger_stays().size() == 1);
    }

    TEST_CASE("ignore_collision - a spawn or a removed pair leaves distant sleeping children alone") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs, drowsy_settings());
        const auto shots = f.create_at(math::vec3(0.0f));
        const auto debris = f.create_at(math::vec3(0.0f));
        (void)f.spawn_ground();
        const auto crate = f.spawn_box(math::vec3(6.0f, 0.5f, 0.0f));
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(crate, scene::parent{debris}));
        REQUIRE(f.physics.ignore_collision(shots, debris));
        const auto old = f.spawn_box(math::vec3(-6.0f, 4.0f, 0.0f), physics::motion_type::STATIC);
        f.run_steps(120);
        REQUIRE(f.physics.is_sleeping(crate));

        SUBCASE("a new body starts asleep and has no old contact to refresh") {
            const auto shot = spawn_sleeping_box(f, math::vec3(-4.0f, 4.0f, 0.0f));
            CONJURE_REQUIRE_OK(f.world.add<scene::parent>(shot, scene::parent{shots}));
            f.physics.push_transforms(STEP);
            REQUIRE(f.physics.is_sleeping(shot));
            f.run_step();
            CHECK(f.physics.is_sleeping(shot));
        }
        SUBCASE("an ignored object is destroyed") {
            REQUIRE(f.physics.ignore_collision(old, debris));
            f.run_steps(120);
            REQUIRE(f.physics.is_sleeping(crate));
            CONJURE_REQUIRE_OK(f.world.destroy_entity(old));
            f.run_step();
        }
        SUBCASE("an existing body gains an ignored ancestor across the room") {
            const auto load = f.spawn_box(math::vec3(-6.0f, 5.0f, 0.0f));
            CONJURE_REQUIRE_OK(f.world.add<scene::parent>(load, scene::parent{debris}));
            f.run_steps(120);
            REQUIRE(f.physics.is_sleeping(load));
            CONJURE_REQUIRE_OK(f.world.add<scene::parent>(old, scene::parent{shots}));
            f.run_step();
            CHECK_FALSE(f.physics.is_sleeping(load));
        }
        CHECK(f.physics.is_sleeping(crate));
        for (const auto &event : f.physics.contact_events()) {
            CHECK(event.a != crate);
            CHECK(event.b != crate);
        }
    }

    TEST_CASE("ignore_collision - Sleep and Start Asleep take effect after changing the pair") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs, drowsy_settings());
        const auto folder = f.create_at(math::vec3(0.0f));
        const auto other = f.spawn_box(math::vec3(8.0f, 0.0f, 0.0f), physics::motion_type::STATIC);
        const auto awake = f.spawn_box(math::vec3(-2.0f, 5.0f, 0.0f));
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(awake, scene::parent{folder}));
        f.run_step();
        REQUIRE_FALSE(f.physics.is_sleeping(awake));
        const auto added = spawn_sleeping_box(f, math::vec3(2.0f, 5.0f, 0.0f));
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(added, scene::parent{folder}));
        SUBCASE("name the bodies") {
            REQUIRE(f.physics.ignore_collision(awake, other));
            REQUIRE(f.physics.ignore_collision(added, other));
        }
        SUBCASE("name their folder") {
            REQUIRE(f.physics.ignore_collision(folder, other));
        }
        CONJURE_REQUIRE_OK(f.physics.sleep(awake));
        f.run_step();
        CHECK(f.physics.is_sleeping(awake));
        CHECK(f.physics.is_sleeping(added));
        CHECK(f.position_of(added).y == 5.0f);
    }

    TEST_CASE("ignore_collision - a trapdoor entering an ignored folder wakes its sleeping load") {
        for (const bool crateFirst : {false, true}) {
            CAPTURE(crateFirst);
            core::jobs::job_system jobs = {};
            physics_fixture f(jobs, drowsy_settings());
            const math::vec3 resting(0.0f, 0.5f, 0.0f);
            auto crate = crateFirst ? f.spawn_box(resting) : ecs::NULL_ENTITY;
            const auto closed = f.create_at(math::vec3(0.0f));
            const auto open = f.create_at(math::vec3(0.0f));
            const auto floor = f.spawn_ground();
            CONJURE_REQUIRE_OK(f.world.add<scene::parent>(floor, scene::parent{closed}));
            if (!crateFirst) {
                crate = f.spawn_box(resting);
            }
            REQUIRE((crate.to_u64() < open.to_u64()) == crateFirst);
            REQUIRE(f.physics.ignore_collision(crate, open));
            f.run_steps(120);
            REQUIRE(f.physics.is_sleeping(crate));
            CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::parent>(floor)).value = open;
            f.run_steps(6);
            CHECK_FALSE(f.physics.is_sleeping(crate));
            CHECK(f.position_of(crate).y < 0.46f);
            CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::parent>(floor)).value = closed;
            f.run_steps(120);
            CHECK(f.position_of(crate).y > 0.46f);
            CHECK(f.physics.is_sleeping(crate));
        }
    }

    TEST_CASE("ignore_collision - quiet steps reuse filtered parent paths") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto folder = f.create_at(math::vec3(0.0f));
        const auto other = f.create_at(math::vec3(0.0f));
        for (u32 i = 0; i < 64; ++i) {
            const auto block = f.spawn_box(math::vec3(2.0f * static_cast<f32>(i), 0.0f, 0.0f),
              physics::motion_type::STATIC);
            CONJURE_REQUIRE_OK(f.world.add<scene::parent>(block, scene::parent{folder}));
        }
        REQUIRE(f.physics.ignore_collision(folder, other));
        f.run_steps(10);
        CONJURE_CHECK_NO_ALLOCATIONS(f.run_steps(4));
    }

    TEST_CASE("contact_events - a sleeping stack reports EXIT once at sleep and ENTER once at wake") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs, drowsy_settings());
        (void)fixture.spawn_ground();
        const ecs::entity box = fixture.spawn_box(math::vec3(0.0f, 0.5f, 0.0f));
        u32 enters = 0;
        u32 exits = 0;
        for (u32 step = 0; step < 120; ++step) {
            fixture.run_step();
            enters += count_kind(fixture.physics.contact_events(), physics::contact_kind::ENTER);
            exits += count_kind(fixture.physics.contact_events(), physics::contact_kind::EXIT);
        }
        CHECK(fixture.settled(box));
        CHECK(enters == 1);
        CHECK(exits == 1);
        CHECK(fixture.physics.contact_events().empty());
        CONJURE_REQUIRE_OK(fixture.physics.wake(box));
        for (u32 step = 0; step < 5; ++step) {
            fixture.run_step();
            enters += count_kind(fixture.physics.contact_events(), physics::contact_kind::ENTER);
        }
        CHECK(enters == 2);
    }

    TEST_CASE("contact_events - a STAY after one sub-shape contact of a compound ends carries a live point") {
        // A floor and a wall in one static compound and a box in the corner: the two sub-shape contacts have
        // different normals, so Jolt keeps them as two manifolds instead of reducing them into one.
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs, awake_settings());
        const ecs::entity corner = fixture.create_at(math::vec3(0.0f));
        physics::box_collider floor = {};
        floor.halfExtents = math::vec3(5.0f, 0.5f, 5.0f);
        floor.offset = math::vec3(0.0f, -0.5f, 0.0f);
        CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(corner, floor));
        physics::capsule_collider wall = {};
        wall.radius = 0.5f;
        wall.halfHeight = 2.0f;
        wall.offset = math::vec3(1.0f, 2.5f, 0.0f);
        CONJURE_REQUIRE_OK(fixture.world.add<physics::capsule_collider>(corner, wall));
        const ecs::entity box = fixture.spawn_box(math::vec3(0.0f, 0.5f, 0.0f));
        fixture.run_steps(30);

        // The box leaves one sub-shape while it keeps touching the other, so one step reports that sub-shape pair
        // REMOVED and the other PERSISTED; the two subcases put the REMOVED record first and last in the run.
        math::vec3 push = math::vec3(0.0f);
        SUBCASE("the box slides away from the wall") {
            push = math::vec3(-2.0f, 0.0f, 0.0f);
        }
        SUBCASE("the box rises along the wall") {
            push = math::vec3(0.0f, 3.0f, 0.0f);
        }
        CONJURE_REQUIRE_OK(fixture.physics.add_impulse(box, push));
        u32 stays = 0;
        for (u32 step = 0; step < 10; ++step) {
            fixture.run_step();
            for (const physics::contact_event &event : fixture.physics.contact_events()) {
                if (event.kind != physics::contact_kind::STAY || !involves(event, corner, box)) {
                    continue;
                }
                CAPTURE(step);
                ++stays;
                CHECK(event.contactCount > 0);
                CHECK(event.normal != math::vec3(0.0f));
            }
        }
        CHECK(stays > 0);
    }

    TEST_CASE("physics_world - editing Is Trigger exits the old kind before entering the new kind") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto floor = f.spawn_ground();
        const auto box = f.spawn_box(math::vec3(0.0f, 0.495f, 0.0f));
        f.run_steps(5);
        for (const bool sensor : {true, false}) {
            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(box)).isTrigger = sensor;
            f.run_step();
            const auto events = f.physics.contact_events();
            REQUIRE(events.size() == 2);
            CHECK(events[0].kind == (sensor ? physics::contact_kind::EXIT : physics::contact_kind::TRIGGER_EXIT));
            CHECK(events[1].kind == (sensor ? physics::contact_kind::TRIGGER_ENTER : physics::contact_kind::ENTER));
            CHECK(f.physics.trigger_stays().empty());
            f.run_step();
            CHECK(f.physics.trigger_stays().size() == (sensor ? 1u : 0u));
            CHECK(f.physics.has_body(floor));
        }
    }

    TEST_CASE("contact_events - a world joining a running simulation dates solid samples at step end") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs, awake_settings());
        (void)f.spawn_ground();
        (void)f.spawn_box(math::vec3(0.0f, 0.495f, 0.0f));
        constexpr u64 START = (u64{1} << 32) + 31;
        scheduled_physics schedule(f);
        schedule.frame.fixedStepIndex = START - 1;
        schedule.run_step();
        REQUIRE(f.physics.contact_events().size() == 1);
        CHECK(f.physics.contact_events().front().kind == physics::contact_kind::ENTER);
        CHECK(f.physics.contact_events().front().stepEnd == START);
        f.run_step();
        REQUIRE(f.physics.contact_events().size() == 1);
        CHECK(f.physics.contact_events().front().kind == physics::contact_kind::STAY);
        CHECK(f.physics.contact_events().front().stepEnd == START + 1);
    }

    TEST_CASE("contact_events - an unrecorded enter takes the first step that retains it") {
        core::jobs::job_system jobs = {};
        auto settings = awake_settings();
        settings.gravity = math::vec3(0.0f);
        settings.maxContactEventsPerStep = 2;
        physics_fixture f(jobs, settings);
        (void)f.spawn_static_trigger(math::vec3(0.0f), math::vec3(8.0f, 1.0f, 1.0f));
        for (u32 i = 0; i < 3; ++i) {
            (void)f.spawn_box(math::vec3(static_cast<f32>(i) * 3.0f, 0.0f, 0.0f));
        }
        testing::log_capture logs = {};
        f.run_step();
        REQUIRE(count_kind(f.physics.contact_events(), physics::contact_kind::TRIGGER_ENTER) == 2);
        REQUIRE(logs.contains(core::log_level::WARN, "contact records dropped"));
        f.run_step();
        const auto events = f.physics.contact_events();
        REQUIRE(events.size() == 1);
        CHECK(events.front().kind == physics::contact_kind::TRIGGER_ENTER);
        CHECK(events.front().stepEnd == 2);
    }

    TEST_CASE("contact_events - a refused change of kind dates both halves to the first observation") {
        core::jobs::job_system jobs = {};
        auto settings = awake_settings();
        settings.gravity = math::vec3(0.0f);
        settings.maxContactEventsPerStep = 2;
        physics_fixture f(jobs, settings);
        const auto ground = f.spawn_ground();
        const auto left = f.spawn_box(math::vec3(-2.0f, 0.495f, 0.0f));
        const auto right = f.spawn_box(math::vec3(2.0f, 0.495f, 0.0f));
        for (const auto box : {left, right}) {
            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(box)).isTrigger = true;
        }
        f.run_steps(2);
        REQUIRE(f.physics.trigger_stays().size() == 2);
        for (const auto box : {left, right}) {
            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(box)).isTrigger = false;
        }
        testing::log_capture logs = {};
        f.run_step();
        const auto sent = f.physics.contact_events();
        REQUIRE(sent.size() == 2);
        REQUIRE(sent[0].kind == physics::contact_kind::TRIGGER_EXIT);
        CHECK(sent[0].stepEnd == 3);
        const auto waiting = involves(sent[0], ground, left) ? right : left;
        REQUIRE(logs.contains(core::log_level::WARN, "contact event buffer full"));
        const auto checkChange = [&](u64 expected) {
            f.run_step();
            const auto retried = f.physics.contact_events();
            REQUIRE(retried.size() == 2);
            CHECK(retried[0].kind == physics::contact_kind::TRIGGER_EXIT);
            CHECK(retried[1].kind == physics::contact_kind::ENTER);
            for (const auto &event : retried) {
                CHECK(involves(event, ground, waiting));
                CHECK(event.stepEnd == expected);
            }
        };
        SUBCASE("both events keep the old step") {
            checkChange(3);
        }
        SUBCASE("reverting a pending change cancels the date too") {
            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(waiting)).isTrigger = true;
            f.run_step();
            REQUIRE(f.physics.trigger_stays().size() == 1);
            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(waiting)).isTrigger = false;
            checkChange(5);
        }
    }

    TEST_CASE("contact_events - swept and destroyed trigger exits retain their date until a visit resumes") {
        core::jobs::job_system jobs = {};
        auto settings = awake_settings();
        settings.gravity = math::vec3(0.0f);
        settings.maxContactEventsPerStep = 2;
        physics_fixture f(jobs, settings);
        const auto sensor = f.spawn_static_trigger(math::vec3(0.0f), math::vec3(8.0f, 1.0f, 1.0f));
        std::array<ecs::entity, 3> boxes = {};
        for (u32 i = 0; i < boxes.size(); ++i) {
            boxes[i] = f.spawn_box(math::vec3(static_cast<f32>(i) * 3.0f, 0.0f, 0.0f));
            f.run_step();
            REQUIRE(f.physics.contact_events().size() == 1);
            CHECK(f.physics.contact_events().front().stepEnd == i + 1);
        }
        testing::log_capture logs = {};
        enum class outcome : u8 { DESTROY_ALL, SEPARATE, DESTROY_WAITING, RECONTACT };
        outcome action = outcome::SEPARATE;
        SUBCASE("the third exit waits in the destruction queue") {
            action = outcome::DESTROY_ALL;
        }
        SUBCASE("the sweep emits the original exit") {
            action = outcome::SEPARATE;
        }
        SUBCASE("destruction keeps the pending exit") {
            action = outcome::DESTROY_WAITING;
        }
        SUBCASE("returning before delivery cancels the old exit") {
            action = outcome::RECONTACT;
        }
        if (action == outcome::DESTROY_ALL) {
            CONJURE_REQUIRE_OK(f.world.destroy_entity(sensor));
        } else {
            for (const auto box : boxes) {
                move_to_height(f, box, 10.0f);
            }
        }
        f.run_step();
        const auto sent = f.physics.contact_events();
        REQUIRE(count_kind(sent, physics::contact_kind::TRIGGER_EXIT) == 2);
        CHECK(sent[0].stepEnd == 4);
        CHECK(sent[1].stepEnd == 4);
        const auto waiting = std::find_if(boxes.begin(), boxes.end(), [&](ecs::entity box) {
            return !involves(sent[0], sensor, box) && !involves(sent[1], sensor, box);
        });
        REQUIRE(waiting != boxes.end());
        u64 expected = 4;
        if (action == outcome::DESTROY_WAITING) {
            CONJURE_REQUIRE_OK(f.world.destroy_entity(*waiting));
        } else if (action == outcome::RECONTACT) {
            move_to_height(f, *waiting, 0.0f);
            f.run_step();
            REQUIRE(f.physics.trigger_stays().size() == 1);
            move_to_height(f, *waiting, 10.0f);
            expected = 6;
        }
        f.run_step();
        const auto last = f.physics.contact_events();
        REQUIRE(last.size() == 1);
        CHECK(last.front().kind == physics::contact_kind::TRIGGER_EXIT);
        CHECK(involves(last.front(), sensor, *waiting));
        CHECK(last.front().stepEnd == expected);
    }

    TEST_CASE("physics_world - an Is Trigger change retries when the previous exit filled the event list") {
        core::jobs::job_system jobs = {};
        auto settings = test_settings();
        settings.maxContactEventsPerStep = 2;
        physics_fixture f(jobs, settings);
        (void)f.spawn_ground();
        const auto left = f.spawn_box(math::vec3(-2.0f, 0.495f, 0.0f));
        const auto right = f.spawn_box(math::vec3(2.0f, 0.495f, 0.0f));
        f.run_steps(5);
        for (const auto box : {left, right}) {
            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(box)).isTrigger = true;
        }
        testing::log_capture logs = {};
        for (u32 i = 0; i < 2; ++i) {
            f.run_step();
            const auto events = f.physics.contact_events();
            REQUIRE(events.size() == 2);
            CHECK(events[0].kind == physics::contact_kind::EXIT);
            CHECK(events[1].kind == physics::contact_kind::TRIGGER_ENTER);
        }
        CHECK(logs.contains(core::log_level::WARN, "contact event buffer full"));
        f.run_step();
        CHECK(f.physics.trigger_stays().size() == 2);
    }

    TEST_CASE("physics_world - a trigger that has ended gives no stay while its exit waits") {
        core::jobs::job_system jobs = {};
        auto settings = awake_settings();
        settings.gravity = math::vec3(0.0f);
        settings.maxContactEventsPerStep = 2;
        physics_fixture f(jobs, settings);
        const auto sensor = f.spawn_static_trigger(math::vec3(0.0f), math::vec3(8.0f, 1.0f, 1.0f));
        std::array<ecs::entity, 3> boxes = {};
        for (u32 index = 0; index < boxes.size(); ++index) {
            boxes[index] = f.spawn_box(math::vec3(static_cast<f32>(index) * 3.0f, 0.0f, 0.0f));
            f.run_step();
            REQUIRE(count_kind(f.physics.contact_events(), physics::contact_kind::TRIGGER_ENTER) == 1);
        }
        for (const auto box : boxes) {
            move_to_height(f, box, 10.0f);
        }
        testing::log_capture logs = {};
        f.run_step();
        const auto sent = f.physics.contact_events();
        REQUIRE(count_kind(sent, physics::contact_kind::TRIGGER_EXIT) == 2);
        CHECK(logs.contains(core::log_level::WARN, "contact event buffer full"));
        CHECK(f.physics.trigger_stays().empty());
        const auto waiting = std::find_if(boxes.begin(), boxes.end(), [&](ecs::entity box) {
            return !involves(sent[0], sensor, box) && !involves(sent[1], sensor, box);
        });
        REQUIRE(waiting != boxes.end());
        SUBCASE("the last exit arrives on the next step") {
            f.run_step();
            const auto last = f.physics.contact_events();
            REQUIRE(count_kind(last, physics::contact_kind::TRIGGER_EXIT) == 1);
            CHECK(involves(last.front(), sensor, *waiting));
            CHECK(f.physics.trigger_stays().empty());
        }
        SUBCASE("return before the late exit continues the visit") {
            move_to_height(f, *waiting, 0.0f);
            f.run_step();
            CHECK(f.physics.contact_events().empty());
            const auto stays = f.physics.trigger_stays();
            REQUIRE(stays.size() == 1);
            const auto &[a, b] = stays.front();
            CHECK(((a == sensor && b == *waiting) || (b == sensor && a == *waiting)));
        }
    }

    TEST_CASE("physics_world - changing two triggers to solids gives no stay while the second exit waits") {
        core::jobs::job_system jobs = {};
        auto settings = awake_settings();
        settings.gravity = math::vec3(0.0f);
        settings.maxContactEventsPerStep = 2;
        physics_fixture f(jobs, settings);
        (void)f.spawn_ground();
        const auto left = f.spawn_box(math::vec3(-2.0f, 0.495f, 0.0f));
        const auto right = f.spawn_box(math::vec3(2.0f, 0.495f, 0.0f));
        for (const auto box : {left, right}) {
            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(box)).isTrigger = true;
        }
        f.run_steps(2);
        REQUIRE(f.physics.trigger_stays().size() == 2);
        for (const auto box : {left, right}) {
            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(box)).isTrigger = false;
        }
        testing::log_capture logs = {};
        for (u32 step = 0; step < 2; ++step) {
            f.run_step();
            const auto events = f.physics.contact_events();
            REQUIRE(events.size() == 2);
            CHECK(events[0].kind == physics::contact_kind::TRIGGER_EXIT);
            CHECK(events[1].kind == physics::contact_kind::ENTER);
            CHECK(f.physics.trigger_stays().empty());
        }
        CHECK(logs.contains(core::log_level::WARN, "contact event buffer full"));
    }

    TEST_CASE("physics_world - trigger stays have an independent counted and warned limit") {
        core::jobs::job_system jobs = {};
        auto settings = test_settings();
        settings.maxContactEventsPerStep = 2;
        physics_fixture f(jobs, settings);
        for (u32 i = 0; i < 4; ++i) {
            const math::vec3 here(static_cast<f32>(i) * 4.0f, 1.0f, 0.0f);
            (void)f.spawn_static_trigger(here, math::vec3(1.0f));
            const auto box = f.spawn_box(here);
            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(box)).gravityFactor = 0.0f;
            f.run_step();
        }
        (void)f.spawn_ground();
        (void)f.spawn_box(math::vec3(20.0f, 0.495f, 0.0f));
        (void)f.spawn_box(math::vec3(24.0f, 0.495f, 0.0f));
        f.run_step();
        REQUIRE(f.physics.contact_events().size() == 2);
        testing::log_capture logs = {};
        const auto before = f.physics.stats().droppedContactEvents;
        REQUIRE(f.physics.trigger_stays().size() == 2);
        CHECK(f.physics.trigger_stays().size() == 2);
        CHECK(f.physics.stats().droppedContactEvents == before + 2);
        CHECK(logs.contains(core::log_level::WARN, "2 trigger stays dropped"));
    }

    TEST_CASE("physics_world - a sleeping overlap stays only between trigger transitions") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs, drowsy_settings());
        (void)fixture.spawn_ground();
        const ecs::entity trigger = fixture.spawn_static_trigger(math::vec3(0.0f, 1.0f, 0.0f), math::vec3(1.0f));
        const ecs::entity box = spawn_sleeping_box(fixture);
        fixture.run_step();
        CHECK(fixture.physics.trigger_stays().empty());
        for (u32 step = 0; step < 5; ++step) {
            fixture.run_step();
            REQUIRE(fixture.physics.is_sleeping(box));
            const auto pairs = fixture.physics.trigger_stays();
            REQUIRE(pairs.size() == 1);
            const auto &[a, b] = pairs.front();
            CHECK(((a == trigger && b == box) || (a == box && b == trigger)));
        }
        math::transform away = {};
        away.position.x = 30.0f;
        CONJURE_REQUIRE_OK(fixture.physics.teleport(box, away));
        fixture.run_step();
        CHECK(fixture.physics.trigger_stays().empty());
    }

    TEST_CASE("regression - code sweep F408 a body that falls asleep inside a static trigger stays inside") {
        // The trigger was a static sensor, which loses a body the moment it falls asleep: TRIGGER_EXIT for a
        // crate still standing on the pressure plate.
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs, drowsy_settings());
        (void)fixture.spawn_ground();
        bool withRigidBody = true;
        bool startAsleep = false;
        SUBCASE("a trigger with a static rigid_body") {}
        SUBCASE("a trigger with a static rigid_body that carries START_ASLEEP") {
            // The flag means nothing on a static body: the trigger is added active all the same, and only an
            // active sensor keeps a body that falls asleep.
            startAsleep = true;
        }
        SUBCASE("a trigger made of a collider alone") {
            withRigidBody = false;
        }
        // The volume stands on the ground, which it must not report, and holds the resting box.
        trigger_tally tally = {};
        tally.trigger = fixture.spawn_static_trigger(
          math::vec3(0.0f, 1.0f, 0.0f),
          math::vec3(2.0f, 1.0f, 2.0f),
          withRigidBody
        );
        if (startAsleep) {
            physics::rigid_body *body = fixture.world.get<physics::rigid_body>(tally.trigger);
            REQUIRE(body != nullptr);
            body->flags = physics::rigid_body_flags::ALLOW_SLEEPING | physics::rigid_body_flags::START_ASLEEP;
        }
        tally.other = fixture.spawn_box(math::vec3(0.0f, 0.5f, 0.0f));
        tally.run(fixture, 120);
        CHECK(fixture.settled(tally.other));
        CHECK(tally.enters == 1);
        CHECK(tally.exits == 0);

        // Awake again it is still the same visit, and the sensor did not wake it by itself before.
        CONJURE_REQUIRE_OK(fixture.physics.wake(tally.other));
        tally.run(fixture, 5);
        CHECK_FALSE(fixture.settled(tally.other));
        CHECK(tally.enters == 1);
        CHECK(tally.exits == 0);

        // It leaves once, when it really leaves.
        math::transform outside = {};
        outside.position = math::vec3(30.0f, 0.5f, 0.0f);
        CONJURE_REQUIRE_OK(fixture.physics.teleport(tally.other, outside));
        tally.run(fixture, 5);
        CHECK(tally.enters == 1);
        CHECK(tally.exits == 1);
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("regression - code sweep F408 a static trigger reports a sleeping body it meets") {
        // A static sensor saw awake bodies only: a volume moved over a sleeping body, or a body created asleep
        // inside one, was never reported.
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs, drowsy_settings());
        (void)fixture.spawn_ground();
        const math::vec3 overTheBox = math::vec3(0.0f, 1.0f, 0.0f);
        const math::vec3 away = math::vec3(30.0f, 1.0f, 0.0f);
        const math::vec3 halfExtents = math::vec3(2.0f, 1.0f, 2.0f);
        trigger_tally tally = {};
        SUBCASE("the body is created asleep inside the trigger") {
            tally.trigger = fixture.spawn_static_trigger(overTheBox, halfExtents);
            tally.other = spawn_sleeping_box(fixture);
        }
        SUBCASE("the trigger is moved over the body through its local_transform") {
            tally.trigger = fixture.spawn_static_trigger(away, halfExtents);
            tally.other = spawn_sleeping_box(fixture);
            tally.run(fixture, 5);
            REQUIRE(tally.enters == 0);
            scene::local_transform *local = fixture.world.get<scene::local_transform>(tally.trigger);
            REQUIRE(local != nullptr);
            local->position = overTheBox;
        }
        SUBCASE("the trigger is teleported over the body") {
            tally.trigger = fixture.spawn_static_trigger(away, halfExtents);
            tally.other = spawn_sleeping_box(fixture);
            tally.run(fixture, 5);
            REQUIRE(tally.enters == 0);
            math::transform pose = {};
            pose.position = overTheBox;
            CONJURE_REQUIRE_OK(fixture.physics.teleport(tally.trigger, pose));
        }
        tally.run(fixture, 30);
        CHECK(tally.enters == 1);
        CHECK(tally.exits == 0);
        // Seeing it did not wake it.
        CHECK(fixture.settled(tally.other));
        CHECK(fixture.physics.active_body_count() == 0);

        // The volume goes away again: the body left it, asleep as it is.
        math::transform pose = {};
        pose.position = away;
        CONJURE_REQUIRE_OK(fixture.physics.teleport(tally.trigger, pose));
        tally.run(fixture, 5);
        CHECK(tally.enters == 1);
        CHECK(tally.exits == 1);
        CHECK(fixture.settled(tally.other));
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("contact_events - a static trigger reports neither static geometry nor another static trigger") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        (void)fixture.spawn_ground();
        // Three static triggers through one another, through the ground and through a static wall.
        const math::vec3 halfExtents = math::vec3(2.0f, 1.0f, 2.0f);
        const ecs::entity first = fixture.spawn_static_trigger(math::vec3(0.0f, 0.5f, 0.0f), halfExtents);
        const ecs::entity second = fixture.spawn_static_trigger(math::vec3(1.0f, 0.5f, 0.0f), halfExtents);
        const ecs::entity third = fixture.spawn_static_trigger(math::vec3(0.0f, 0.5f, 1.0f), halfExtents, false);
        (void)fixture.spawn_box(math::vec3(0.0f, 1.0f, 0.0f), physics::motion_type::STATIC);
        for (u32 step = 0; step < 10; ++step) {
            fixture.run_step();
            CAPTURE(step);
            CHECK(fixture.physics.contact_events().empty());
        }
        CHECK(fixture.physics.body_count() == 5);
        // Jolt keeps the three active; to the engine they are static bodies: never awake, never counted.
        CHECK(fixture.physics.active_body_count() == 0);
        CHECK(fixture.physics.stats().activeBodies == 0);
        for (const ecs::entity trigger : {first, second, third}) {
            CAPTURE(trigger.index);
            CHECK(fixture.physics.is_sleeping(trigger));
            // wake and sleep stay the no-ops they are on every static body.
            CONJURE_CHECK_OK(fixture.physics.sleep(trigger));
            CONJURE_CHECK_OK(fixture.physics.wake(trigger));
        }
        fixture.run_step();
        CHECK(fixture.physics.stats().droppedCommands == 0);
        CHECK(fixture.physics.active_body_count() == 0);
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("regression - code sweep F408 bodies inside a static trigger leave the contact budget to other pairs") {
        // Jolt reports a pair with a static trigger as persisted in every step, asleep or not. Recorded, those
        // reports filled maxContactEventsPerStep for as long as the bodies stayed inside, and the records that
        // make another pair's ENTER or EXIT were dropped.
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = drowsy_settings();
        settings.maxContactEventsPerStep = 12;
        physics_fixture fixture(jobs, settings);
        const ecs::entity ground = fixture.spawn_ground();
        // Two trigger colliders over the same six boxes: two sub-shape contacts per box, twelve records in the
        // step they enter, which is the whole budget.
        const ecs::entity zone =
          fixture.spawn_static_trigger(math::vec3(0.0f, 1.0f, 0.0f), math::vec3(20.0f, 1.0f, 2.0f));
        physics::sphere_collider second = {};
        second.radius = 20.0f;
        second.isTrigger = true;
        CONJURE_REQUIRE_OK(fixture.world.add<physics::sphere_collider>(zone, second));
        std::array<ecs::entity, 6> boxes = {};
        for (u32 index = 0; index < boxes.size(); ++index) {
            const f32 x = static_cast<f32>(index) * 2.0f - 5.0f;
            boxes[index] = spawn_sleeping_box(fixture, math::vec3(x, 0.5f, 0.0f));
        }
        testing::log_capture logs = {};
        trigger_tally inside = {};
        inside.run(fixture, 1);
        CHECK(inside.enters == boxes.size());
        inside.run(fixture, 10);
        CHECK(inside.enters == boxes.size());
        CHECK(inside.exits == 0);
        CHECK(fixture.physics.stats().droppedContactEvents == 0);

        // A solid pair far from the trigger still gets its ENTER, and nothing is dropped to make room for it.
        const ecs::entity crate = fixture.spawn_box(math::vec3(40.0f, 0.55f, 0.0f));
        u32 enters = 0;
        for (u32 step = 0; step < 20; ++step) {
            fixture.run_step();
            for (const physics::contact_event &event : fixture.physics.contact_events()) {
                CAPTURE(step);
                CHECK(involves(event, ground, crate));
                enters += event.kind == physics::contact_kind::ENTER ? 1u : 0u;
            }
        }
        CHECK(enters == 1);
        CHECK(fixture.physics.stats().droppedContactEvents == 0);
        CHECK(logs.count(core::log_level::WARN) == 0);
        for (u32 index = 0; index < boxes.size(); ++index) {
            CAPTURE(index);
            CHECK(fixture.settled(boxes[index]));
        }
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("regression - code sweep F408 a trigger that becomes kinematic reports static geometry it overlaps") {
        // Whether a kinematic sensor meets bodies that do not move is a flag of the Jolt body. It was set where
        // the body is created and where its shape is rebuilt, so a trigger that became kinematic by a motion
        // type written into its rigid_body went on without it.
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = awake_settings();
        settings.gravity = math::vec3(0.0f);
        physics_fixture fixture(jobs, settings);
        trigger_tally tally = {};
        tally.other = fixture.spawn_box(math::vec3(0.0f), physics::motion_type::STATIC);
        tally.trigger = fixture.create_at(math::vec3(0.0f));
        physics::rigid_body body = {};
        physics::box_collider volume = {};
        volume.halfExtents = math::vec3(2.0f);
        volume.isTrigger = true;
        const auto become = [&](physics::motion_type motion) {
            physics::rigid_body *authored = fixture.world.get<physics::rigid_body>(tally.trigger);
            REQUIRE(authored != nullptr);
            authored->motionType = motion;
            tally.run(fixture, 5);
        };

        SUBCASE("a dynamic trigger that becomes kinematic keeps the wall it is in") {
            body.motionType = physics::motion_type::DYNAMIC;
            CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(tally.trigger, body));
            CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(tally.trigger, volume));
            tally.run(fixture, 5);
            REQUIRE(tally.enters == 1);
            become(physics::motion_type::KINEMATIC);
            CHECK(tally.enters == 1);
            CHECK(tally.exits == 0);
            become(physics::motion_type::DYNAMIC);
            CHECK(tally.enters == 1);
            CHECK(tally.exits == 0);
        }
        SUBCASE("a static trigger that becomes kinematic enters the wall it is in and leaves it as a static one") {
            body.motionType = physics::motion_type::STATIC;
            CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(tally.trigger, body));
            CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(tally.trigger, volume));
            tally.run(fixture, 5);
            REQUIRE(tally.enters == 0);
            become(physics::motion_type::KINEMATIC);
            CHECK(tally.enters == 1);
            CHECK(tally.exits == 0);
            become(physics::motion_type::STATIC);
            CHECK(tally.enters == 1);
            CHECK(tally.exits == 1);
            become(physics::motion_type::KINEMATIC);
            CHECK(tally.enters == 2);
            CHECK(tally.exits == 1);
        }
        CHECK(fixture.position_of(tally.trigger) == math::vec3(0.0f));
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("contact_events - a static body that turns into a trigger sees the sleeping body inside it") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs, drowsy_settings());
        (void)fixture.spawn_ground();
        // A static body with one solid sphere, 20 m to the side of a box that sleeps at the origin.
        const ecs::entity zone = fixture.create_at(math::vec3(0.0f, 1.0f, 0.0f));
        SUBCASE("a body with a static rigid_body is converted in place") {
            physics::rigid_body body = {};
            body.motionType = physics::motion_type::STATIC;
            CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(zone, body));
        }
        SUBCASE("a body made of colliders alone is replaced") {}
        physics::sphere_collider solid = {};
        solid.offset = math::vec3(20.0f, 0.0f, 0.0f);
        CONJURE_REQUIRE_OK(fixture.world.add<physics::sphere_collider>(zone, solid));
        trigger_tally tally = {};
        tally.trigger = zone;
        tally.other = spawn_sleeping_box(fixture);
        tally.run(fixture, 5);
        REQUIRE(fixture.physics.has_body(zone));
        REQUIRE(tally.enters == 0);

        // Both changes reach the same push, so the body goes from solid to trigger in one rebuild.
        physics::box_collider volume = {};
        volume.halfExtents = math::vec3(2.0f, 1.0f, 2.0f);
        volume.isTrigger = true;
        CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(zone, volume));
        CONJURE_REQUIRE_OK(fixture.world.remove<physics::sphere_collider>(zone));
        tally.run(fixture, 30);
        CHECK(fixture.physics.has_body(zone));
        CHECK(fixture.physics.body_count() == 3);
        CHECK(tally.enters == 1);
        CHECK(tally.exits == 0);
        CHECK(fixture.settled(tally.other));
        CHECK(fixture.physics.active_body_count() == 0);
        CONJURE_CHECK_OK(fixture.physics.validate());

        // And back to solid, away from the box: the trigger is gone, so the box left it.
        CONJURE_REQUIRE_OK(fixture.world.add<physics::sphere_collider>(zone, solid));
        CONJURE_REQUIRE_OK(fixture.world.remove<physics::box_collider>(zone));
        tally.run(fixture, 5);
        CHECK(tally.enters == 1);
        CHECK(tally.exits == 1);
        CHECK(fixture.settled(tally.other));
        CHECK(fixture.physics.active_body_count() == 0);
        std::array<ecs::entity, 2> out = {};
        CHECK(fixture.physics.overlap_sphere(math::vec3(20.0f, 1.0f, 0.0f), 0.1f, out) == 1);
        CHECK(out[0] == zone);
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("contact_events - a static trigger changes its motion type without losing the body inside it") {
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = drowsy_settings();
        settings.gravity = math::vec3(0.0f);
        physics_fixture fixture(jobs, settings);
        trigger_tally tally = {};
        tally.trigger = fixture.spawn_static_trigger(math::vec3(0.0f), math::vec3(2.0f));
        // No gravity and no ground: the box hangs inside the volume and falls asleep there.
        tally.other = fixture.spawn_box(math::vec3(0.0f));
        tally.run(fixture, 60);
        REQUIRE(fixture.settled(tally.other));
        REQUIRE(tally.enters == 1);

        // Static to kinematic and back: an awake sensor either way, so the sleeping box stays inside.
        for (const physics::motion_type motion : {physics::motion_type::KINEMATIC, physics::motion_type::STATIC}) {
            CAPTURE(static_cast<u32>(motion));
            physics::rigid_body *body = fixture.world.get<physics::rigid_body>(tally.trigger);
            REQUIRE(body != nullptr);
            body->motionType = motion;
            tally.run(fixture, 30);
            CHECK(tally.enters == 1);
            CHECK(tally.exits == 0);
            CHECK(fixture.settled(tally.other));
            CHECK(fixture.position_of(tally.trigger) == math::vec3(0.0f));
            CONJURE_CHECK_OK(fixture.physics.validate());
        }
        // Only the static one is left out of the count of active bodies.
        CHECK(fixture.physics.active_body_count() == 0);
    }

    TEST_CASE("contact_events - a static trigger does not move by a velocity") {
        // To Jolt the static trigger is a kinematic body, which a velocity would move.
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = awake_settings();
        settings.gravity = math::vec3(0.0f);
        physics_fixture fixture(jobs, settings);
        const math::vec3 linear = math::vec3(5.0f, 0.0f, 0.0f);
        const math::vec3 angular = math::vec3(0.0f, 3.0f, 0.0f);
        const ecs::entity trigger = fixture.create_at(math::vec3(0.0f));
        physics::rigid_body body = {};
        body.linearVelocity = linear;
        body.angularVelocity = angular;
        physics::box_collider volume = {};
        volume.isTrigger = true;
        SUBCASE("authored in the rigid_body it is created with") {
            body.motionType = physics::motion_type::STATIC;
            CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(trigger, body));
            CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(trigger, volume));
            fixture.run_step();
        }
        SUBCASE("left over from the dynamic trigger it was") {
            CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(trigger, body));
            CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(trigger, volume));
            fixture.run_steps(10);
            REQUIRE(fixture.position_of(trigger).x > 0.5f);
            physics::rigid_body *moving = fixture.world.get<physics::rigid_body>(trigger);
            REQUIRE(moving != nullptr);
            moving->motionType = physics::motion_type::STATIC;
            fixture.run_step();
        }
        SUBCASE("left over from the static solid it was") {
            // A static body keeps the velocities it was created with; they must not come to life when a
            // collider change makes it a trigger.
            body.motionType = physics::motion_type::STATIC;
            CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(trigger, body));
            CONJURE_REQUIRE_OK(fixture.world.add<physics::sphere_collider>(trigger));
            fixture.run_step();
            CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(trigger, volume));
            CONJURE_REQUIRE_OK(fixture.world.remove<physics::sphere_collider>(trigger));
            fixture.run_step();
        }
        const std::optional<math::transform> before = fixture.physics.body_pose(trigger);
        REQUIRE(before.has_value());
        fixture.run_steps(30);
        const std::optional<math::transform> after = fixture.physics.body_pose(trigger);
        REQUIRE(after.has_value());
        CHECK(after->position == before->position);
        CHECK(testing::approx_equal(after->rotation, before->rotation, 1.0e-6f));
        CHECK(fixture.physics.is_sleeping(trigger));
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("contact_events - a character walking through a static trigger enters it once and leaves it once") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        (void)fixture.spawn_ground();
        trigger_tally tally = {};
        tally.trigger = fixture.spawn_static_trigger(math::vec3(3.0f, 1.0f, 0.0f), math::vec3(1.0f, 1.0f, 2.0f));
        tally.other = fixture.spawn_character(math::vec3(0.0f));
        // A second and a half before it sets off, three metres in a second and a half, then it stands inside.
        tally.run(fixture, 90);
        CHECK(tally.enters == 0);
        const auto walk = [&](f32 speed, u32 steps) {
            for (u32 step = 0; step < steps; ++step) {
                CAPTURE(step);
                CONJURE_REQUIRE_OK(fixture.physics.character_move(tally.other, math::vec3(speed, 0.0f, 0.0f)));
                tally.run(fixture, 1);
            }
        };
        walk(2.0f, 90);
        walk(0.0f, 120);
        CHECK(fixture.position_of(tally.other).x == doctest::Approx(3.0f).epsilon(0.05));
        CHECK(tally.enters == 1);
        CHECK(tally.exits == 0);
        walk(2.0f, 90);
        CHECK(tally.enters == 1);
        CHECK(tally.exits == 1);
    }

    TEST_CASE("regression - code sweep F063 contacts over the budget keep every ENTER matched by one EXIT") {
        for_each_job_mode([](core::jobs::job_system &jobs) {
            // Twenty boxes that touch the ground or hang above it, without gravity, and eight records a step.
            physics::physics_settings settings = awake_settings();
            settings.gravity = math::vec3(0.0f);
            settings.maxContactEventsPerStep = 8;
            physics_fixture fixture(jobs, settings);
            (void)fixture.spawn_ground();
            std::array<ecs::entity, 20> boxes = {};
            for (u32 index = 0; index < boxes.size(); ++index) {
                boxes[index] = fixture.spawn_box(math::vec3(static_cast<f32>(index) * 1.5f - 14.0f, 0.5f, 0.0f));
            }
            testing::log_capture logs = {};
            pair_ledger ledger = {};
            const auto run = [&](u32 steps) {
                for (u32 step = 0; step < steps; ++step) {
                    fixture.run_step();
                    CHECK(fixture.physics.contact_events().size() <= 8);
                    ledger.read(fixture.physics.contact_events());
                }
            };
            const auto move = [&](u32 first, u32 last, f32 height) {
                for (u32 index = first; index < last; ++index) {
                    move_to_height(fixture, boxes[index], height);
                }
            };
            run(10);
            // Eight events a step, twenty contacts: each has been reported by now.
            CHECK(ledger.open_count() == 20);
            // Twenty contacts end in one step.
            move(0, 20, 6.0f);
            run(10);
            CHECK(ledger.open_count() == 0);
            // Ten start; then those ten end in the step in which the other ten start.
            move(0, 10, 0.5f);
            run(4);
            move(0, 10, 6.0f);
            move(10, 20, 0.5f);
            run(10);
            for (u32 index = 0; index < 10; ++index) {
                CAPTURE(index);
                CHECK_FALSE(ledger.of(boxes[index]).open);
            }
            move(10, 20, 6.0f);
            run(10);
            CHECK(ledger.open_count() == 0);
            // Each box touched the ground twice, and each contact was reported once at its start and once at
            // its end.
            CHECK(ledger.pairs.size() == boxes.size());
            for (const auto &pair : ledger.pairs) {
                CHECK(pair.second.enters == 2);
                CHECK(pair.second.exits == 2);
            }
            CHECK(fixture.physics.stats().droppedContactEvents > 0);
            CHECK(logs.contains(core::log_level::WARN, "maxContactEventsPerStep"));
            CONJURE_CHECK_OK(fixture.physics.validate());
        });
    }

    TEST_CASE("regression - code sweep F063 a contact whose ENTER found no room is reported once there is room") {
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = awake_settings();
        settings.gravity = math::vec3(0.0f);
        settings.maxContactEventsPerStep = 4;
        physics_fixture fixture(jobs, settings);
        SUBCASE("solid bodies on the ground") {
            (void)fixture.spawn_ground();
        }
        SUBCASE("bodies inside a static trigger") {
            (void)fixture.spawn_static_trigger(math::vec3(0.0f, 0.5f, 0.0f), math::vec3(20.0f, 1.0f, 2.0f));
        }
        // Six contacts start in the first step, which has room for four.
        std::array<ecs::entity, 6> boxes = {};
        for (u32 index = 0; index < boxes.size(); ++index) {
            boxes[index] = fixture.spawn_box(math::vec3(static_cast<f32>(index) * 2.0f - 5.0f, 0.5f, 0.0f));
        }
        testing::log_capture logs = {};
        pair_ledger ledger = {};
        const auto run = [&](u32 steps) {
            for (u32 step = 0; step < steps; ++step) {
                fixture.run_step();
                CHECK(fixture.physics.contact_events().size() <= 4);
                ledger.read(fixture.physics.contact_events());
            }
        };
        run(5);
        // Two of the contacts that were reported end.
        std::array<bool, 6> lifted = {};
        u32 liftedCount = 0;
        for (u32 index = 0; index < boxes.size() && liftedCount < 2; ++index) {
            if (ledger.of(boxes[index]).open) {
                move_to_height(fixture, boxes[index], 30.0f);
                lifted[index] = true;
                ++liftedCount;
            }
        }
        REQUIRE(liftedCount == 2);
        run(6);
        // Every contact that goes on has been reported, once, and the two that ended have their EXIT.
        for (u32 index = 0; index < boxes.size(); ++index) {
            CAPTURE(index);
            const pair_ledger::entry pair = ledger.of(boxes[index]);
            CHECK(pair.enters == 1);
            CHECK(pair.exits == (lifted[index] ? 1u : 0u));
            CHECK(pair.open == !lifted[index]);
        }
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("regression - code sweep F063 a contact that is over before its late ENTER gets neither event") {
        // What a short budget costs (the limits in contact_events.h). Twenty contacts start in a step that
        // reports eight, and all twenty end in the next one, by parting or with the destruction of the body.
        // The eight that were reported get their EXIT; the twelve whose ENTER was still owed are never
        // reported.
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = awake_settings();
        settings.gravity = math::vec3(0.0f);
        settings.maxContactEventsPerStep = 8;
        physics_fixture fixture(jobs, settings);
        (void)fixture.spawn_ground();
        std::array<ecs::entity, 20> boxes = {};
        for (u32 index = 0; index < boxes.size(); ++index) {
            boxes[index] = fixture.spawn_box(math::vec3(static_cast<f32>(index) * 2.0f - 19.0f, 0.5f, 0.0f));
        }
        testing::log_capture logs = {};
        pair_ledger ledger = {};
        fixture.run_step();
        ledger.read(fixture.physics.contact_events());
        REQUIRE(ledger.open_count() == 8);
        SUBCASE("the bodies part") {
            for (const ecs::entity box : boxes) {
                move_to_height(fixture, box, 30.0f);
            }
        }
        SUBCASE("the bodies are destroyed") {
            for (const ecs::entity box : boxes) {
                CONJURE_REQUIRE_OK(fixture.world.destroy_entity(box));
            }
        }
        for (u32 step = 0; step < 6; ++step) {
            fixture.run_step();
            ledger.read(fixture.physics.contact_events());
        }
        u32 reported = 0;
        for (u32 index = 0; index < boxes.size(); ++index) {
            CAPTURE(index);
            const pair_ledger::entry pair = ledger.of(boxes[index]);
            CHECK(pair.enters <= 1);
            CHECK(pair.exits == pair.enters);
            reported += pair.enters;
        }
        CHECK(reported == 8);
        CHECK(ledger.open_count() == 0);
        CHECK(fixture.physics.stats().droppedContactEvents >= 12);
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("regression - code sweep F063 a pair that touches again before its late EXIT counts as one contact") {
        // Four contacts and two events a step. All four end in one step, so two exits have to wait, and the
        // two pairs they belong to touch again in the very next step: for those the contact goes on, without
        // the EXIT and without a second ENTER.
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = awake_settings();
        settings.gravity = math::vec3(0.0f);
        settings.maxContactEventsPerStep = 2;
        physics_fixture fixture(jobs, settings);
        (void)fixture.spawn_ground();
        std::array<ecs::entity, 4> boxes = {};
        for (u32 index = 0; index < boxes.size(); ++index) {
            boxes[index] = fixture.spawn_box(math::vec3(static_cast<f32>(index) * 2.0f - 3.0f, 0.5f, 0.0f));
        }
        testing::log_capture logs = {};
        pair_ledger ledger = {};
        const auto run = [&](u32 steps) {
            for (u32 step = 0; step < steps; ++step) {
                fixture.run_step();
                ledger.read(fixture.physics.contact_events());
            }
        };
        run(6);
        REQUIRE(ledger.open_count() == 4);
        for (const ecs::entity box : boxes) {
            move_to_height(fixture, box, 30.0f);
        }
        run(1);
        std::vector<ecs::entity> waiting = {};
        for (const ecs::entity box : boxes) {
            if (ledger.of(box).open) {
                waiting.push_back(box);
            }
        }
        REQUIRE(waiting.size() == 2);
        for (const ecs::entity box : waiting) {
            move_to_height(fixture, box, 0.5f);
        }
        run(1);
        CHECK(count_kind(fixture.physics.contact_events(), physics::contact_kind::STAY) == 2);
        run(4);
        for (const ecs::entity box : waiting) {
            const pair_ledger::entry pair = ledger.of(box);
            CHECK(pair.open);
            CHECK(pair.enters == 1);
            CHECK(pair.exits == 0);
            move_to_height(fixture, box, 30.0f);
        }
        run(4);
        for (u32 index = 0; index < boxes.size(); ++index) {
            CAPTURE(index);
            const pair_ledger::entry pair = ledger.of(boxes[index]);
            CHECK_FALSE(pair.open);
            CHECK(pair.enters == 1);
            CHECK(pair.exits == 1);
        }
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("regression - code sweep F063 an ENTER that the budget made late has impulse 0") {
        // Twelve boxes land in the same step at 5 m/s and a step reports four events. The impulse is
        // estimated from the record of the step a contact starts in, so only the four reported then have one.
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = awake_settings();
        settings.gravity = math::vec3(0.0f);
        settings.maxContactEventsPerStep = 4;
        REQUIRE(settings.estimateContactImpulses);
        physics_fixture fixture(jobs, settings);
        (void)fixture.spawn_ground();
        for (u32 index = 0; index < 12; ++index) {
            const ecs::entity box = fixture.create_at(math::vec3(static_cast<f32>(index) * 2.0f - 11.0f, 0.52f, 0.0f));
            physics::rigid_body body = {};
            body.linearDamping = 0.0f;
            body.linearVelocity = math::vec3(0.0f, -5.0f, 0.0f);
            CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(box, body));
            CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(box));
        }
        testing::log_capture logs = {};
        u32 onTime = 0;
        u32 late = 0;
        bool landed = false;
        for (u32 step = 0; step < 30; ++step) {
            fixture.run_step();
            const bool firstStep = !landed;
            for (const physics::contact_event &event : fixture.physics.contact_events()) {
                if (event.kind != physics::contact_kind::ENTER) {
                    continue;
                }
                landed = true;
                CAPTURE(step);
                if (firstStep) {
                    ++onTime;
                    CHECK(event.impulse > 0.5f);
                } else {
                    ++late;
                    CHECK(event.impulse == 0.0f);
                }
            }
        }
        CHECK(onTime == 4);
        CHECK(late == 8);
    }

    TEST_CASE("regression - code sweep F063 with fewer events a step than contacts each gets one ENTER then one EXIT") {
        for_each_job_mode([](core::jobs::job_system &jobs) {
            // Twenty-four contacts and four events a step.
            physics::physics_settings settings = awake_settings();
            settings.gravity = math::vec3(0.0f);
            settings.maxContactEventsPerStep = 4;
            physics_fixture fixture(jobs, settings);
            const ecs::entity ground = fixture.spawn_ground();
            std::array<ecs::entity, 24> boxes = {};
            for (u32 index = 0; index < boxes.size(); ++index) {
                boxes[index] = fixture.spawn_box(math::vec3(static_cast<f32>(index) * 1.5f - 17.0f, 0.5f, 0.0f));
            }
            testing::log_capture logs = {};
            // What each box was told about its contact with the ground, in the order of the events.
            std::map<u64, std::vector<physics::contact_kind>> told = {};
            const auto run = [&](u32 steps) {
                for (u32 step = 0; step < steps; ++step) {
                    fixture.run_step();
                    const std::span<const physics::contact_event> events = fixture.physics.contact_events();
                    CHECK(events.size() <= 4);
                    for (const physics::contact_event &event : events) {
                        if (event.kind == physics::contact_kind::STAY) {
                            continue;
                        }
                        REQUIRE((event.a == ground || event.b == ground));
                        told[(event.a == ground ? event.b : event.a).to_u64()].push_back(event.kind);
                    }
                }
            };
            const std::vector<physics::contact_kind> entered = {physics::contact_kind::ENTER};
            const std::vector<physics::contact_kind> enteredAndLeft = {
                physics::contact_kind::ENTER,
                physics::contact_kind::EXIT,
            };
            // Six steps have room for the twenty-four ENTER events; the rest is margin.
            run(12);
            for (const ecs::entity box : boxes) {
                CAPTURE(box.to_u64());
                CHECK(told[box.to_u64()] == entered);
            }
            for (const ecs::entity box : boxes) {
                move_to_height(fixture, box, 6.0f);
            }
            run(12);
            for (const ecs::entity box : boxes) {
                CAPTURE(box.to_u64());
                CHECK(told[box.to_u64()] == enteredAndLeft);
            }
            CHECK(told.size() == boxes.size());
            CONJURE_CHECK_OK(fixture.physics.validate());
        });
    }

    TEST_CASE("regression - code sweep F063 a pair table that is full delays an ENTER and loses nothing") {
        core::jobs::job_system jobs = {};
        // Room for twelve pairs and two events a step. Eight contacts end in the step in which eight others
        // start: the pairs that ended keep their entries until their EXIT has found room, so the table
        // fills up while the new pairs arrive.
        physics::physics_settings settings = awake_settings();
        settings.gravity = math::vec3(0.0f);
        settings.maxContactEventsPerStep = 2;
        settings.maxBodyPairs = 12;
        physics_fixture fixture(jobs, settings);
        (void)fixture.spawn_ground();
        std::array<ecs::entity, 16> boxes = {};
        for (u32 index = 0; index < boxes.size(); ++index) {
            const f32 height = index < 8 ? 0.5f : 6.0f;
            boxes[index] = fixture.spawn_box(math::vec3(static_cast<f32>(index) * 1.5f - 11.0f, height, 0.0f));
        }
        testing::log_capture logs = {};
        pair_ledger ledger = {};
        const auto run = [&](u32 steps) {
            for (u32 step = 0; step < steps; ++step) {
                fixture.run_step();
                CHECK(fixture.physics.contact_events().size() <= 2);
                ledger.read(fixture.physics.contact_events());
                CONJURE_CHECK_OK(fixture.physics.validate());
            }
        };
        run(10);
        REQUIRE(ledger.open_count() == 8);
        for (u32 index = 0; index < boxes.size(); ++index) {
            move_to_height(fixture, boxes[index], index < 8 ? 6.0f : 0.5f);
        }
        run(30);
        for (u32 index = 0; index < boxes.size(); ++index) {
            CAPTURE(index);
            const pair_ledger::entry pair = ledger.of(boxes[index]);
            CHECK(pair.enters == 1);
            CHECK(pair.exits == (index < 8 ? 1u : 0u));
        }
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - code sweep F416 destroying many bodies at rest reports one EXIT for each contact") {
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = awake_settings();
        settings.gravity = math::vec3(0.0f);
        physics_fixture fixture(jobs, settings);
        const ecs::entity ground = fixture.spawn_ground();
        const auto place_of = [](u32 index) {
            const f32 x = static_cast<f32>(index % 20) * 1.5f - 14.0f;
            const f32 z = static_cast<f32>(index / 20) * 1.5f - 7.0f;
            return math::vec3(x, 0.5f, z);
        };
        std::array<ecs::entity, 200> boxes = {};
        for (u32 index = 0; index < boxes.size(); ++index) {
            boxes[index] = fixture.spawn_box(place_of(index));
        }
        pair_ledger ledger = {};
        const auto run = [&](u32 steps) {
            for (u32 step = 0; step < steps; ++step) {
                fixture.run_step();
                ledger.read(fixture.physics.contact_events());
                CONJURE_CHECK_OK(fixture.physics.validate());
            }
        };
        const auto exits_now = [&] {
            return count_kind(fixture.physics.contact_events(), physics::contact_kind::EXIT);
        };
        run(3);
        REQUIRE(ledger.open_count() == 200);

        SUBCASE("every box in one frame") {
            for (const ecs::entity box : boxes) {
                CONJURE_REQUIRE_OK(fixture.world.destroy_entity(box));
            }
            // Before the next step too: the pairs of the destroyed bodies are still there, and known to be.
            CONJURE_CHECK_OK(fixture.physics.validate());
            run(1);
            CHECK(exits_now() == 200);
            CHECK(fixture.physics.contact_events().size() == 200);
            for (const physics::contact_event &event : fixture.physics.contact_events()) {
                CHECK((event.a == ground || event.b == ground));
            }
            CHECK(ledger.open_count() == 0);
            run(2);
            CHECK(fixture.physics.contact_events().empty());
        }
        SUBCASE("every second box and the ground") {
            CONJURE_REQUIRE_OK(fixture.world.destroy_entity(ground));
            for (u32 index = 0; index < boxes.size(); index += 2) {
                CONJURE_REQUIRE_OK(fixture.world.destroy_entity(boxes[index]));
            }
            CONJURE_CHECK_OK(fixture.physics.validate());
            run(1);
            // A pair whose two bodies were destroyed ends once.
            CHECK(exits_now() == 200);
            CHECK(ledger.open_count() == 0);
            run(2);
            CHECK(fixture.physics.contact_events().empty());
        }
        SUBCASE("every second box, then the rest") {
            for (u32 index = 0; index < boxes.size(); index += 2) {
                CONJURE_REQUIRE_OK(fixture.world.destroy_entity(boxes[index]));
            }
            run(1);
            CHECK(exits_now() == 100);
            CHECK(count_kind(fixture.physics.contact_events(), physics::contact_kind::STAY) == 100);
            CHECK(ledger.open_count() == 100);
            for (u32 index = 1; index < boxes.size(); index += 2) {
                CONJURE_REQUIRE_OK(fixture.world.destroy_entity(boxes[index]));
            }
            run(1);
            CHECK(exits_now() == 100);
            CHECK(ledger.open_count() == 0);
        }
        SUBCASE("boxes replaced in the frame they are destroyed in") {
            std::array<ecs::entity, 50> replacements = {};
            for (u32 index = 0; index < replacements.size(); ++index) {
                CONJURE_REQUIRE_OK(fixture.world.destroy_entity(boxes[index]));
                replacements[index] = fixture.spawn_box(place_of(index));
            }
            run(2);
            for (u32 index = 0; index < replacements.size(); ++index) {
                CAPTURE(index);
                const pair_ledger::entry old = ledger.of(boxes[index]);
                CHECK(old.exits == 1);
                CHECK_FALSE(old.open);
                const pair_ledger::entry replacement = ledger.of(replacements[index]);
                CHECK(replacement.enters == 1);
                CHECK(replacement.open);
            }
            CHECK(ledger.open_count() == 200);
        }
        SUBCASE("a body that touches nothing") {
            const ecs::entity loner = fixture.spawn_box(math::vec3(0.0f, 20.0f, 0.0f));
            run(2);
            CONJURE_REQUIRE_OK(fixture.world.destroy_entity(loner));
            run(1);
            CHECK(exits_now() == 0);
            CHECK(ledger.open_count() == 200);
        }
    }

    TEST_CASE("regression - code sweep F416 bodies destroyed inside a static trigger each report TRIGGER_EXIT") {
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = awake_settings();
        settings.gravity = math::vec3(0.0f);
        physics_fixture fixture(jobs, settings);
        (void)fixture.spawn_static_trigger(math::vec3(0.0f, 0.5f, 0.0f), math::vec3(40.0f, 1.0f, 2.0f));
        std::array<ecs::entity, 40> boxes = {};
        for (u32 index = 0; index < boxes.size(); ++index) {
            boxes[index] = fixture.spawn_box(math::vec3(static_cast<f32>(index) * 1.5f - 29.0f, 0.5f, 0.0f));
        }
        trigger_tally tally = {};
        tally.run(fixture, 4);
        REQUIRE(tally.enters == 40);
        REQUIRE(tally.exits == 0);
        for (u32 index = 0; index < 25; ++index) {
            CONJURE_REQUIRE_OK(fixture.world.destroy_entity(boxes[index]));
        }
        CONJURE_CHECK_OK(fixture.physics.validate());
        fixture.run_step();
        CHECK(count_kind(fixture.physics.contact_events(), physics::contact_kind::TRIGGER_EXIT) == 25);
        CHECK(fixture.physics.contact_events().size() == 25);
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("regression - code sweep F063 a step over the contact budget allocates nothing") {
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = awake_settings();
        settings.gravity = math::vec3(0.0f);
        settings.maxContactEventsPerStep = 8;
        physics_fixture fixture(jobs, settings);
        (void)fixture.spawn_ground();
        std::array<ecs::entity, 20> boxes = {};
        for (u32 index = 0; index < boxes.size(); ++index) {
            boxes[index] = fixture.spawn_box(math::vec3(static_cast<f32>(index) * 1.5f - 14.0f, 0.5f, 0.0f));
        }
        const auto move_all = [&](f32 height) {
            for (const ecs::entity box : boxes) {
                move_to_height(fixture, box, height);
            }
        };
        // Two rounds first: they use up the warnings of a full budget, whose text allocates (the first eight
        // of each are logged).
        for (u32 round = 0; round < 2; ++round) {
            fixture.run_steps(10);
            move_all(6.0f);
            fixture.run_steps(6);
            move_all(0.5f);
        }
        fixture.run_steps(10);
        const u32 droppedBefore = fixture.physics.stats().droppedContactEvents;
        // Twenty contacts end in one step, then start again in one step: every path of the repair runs.
        const auto checked_steps = [&](u32 steps) {
            for (u32 step = 0; step < steps; ++step) {
                CAPTURE(step);
                CONJURE_CHECK_NO_ALLOCATIONS(fixture.physics.push_transforms(STEP));
                if (step == 0) {
                    // Jolt rebuilds a broadphase tree in the step after the boxes moved, with two allocations
                    // of its own whatever the contact budget is.
                    fixture.physics.step(STEP);
                } else {
                    CONJURE_CHECK_NO_ALLOCATIONS(fixture.physics.step(STEP));
                }
                CONJURE_CHECK_NO_ALLOCATIONS(fixture.physics.pull_transforms());
                CONJURE_CHECK_NO_ALLOCATIONS(fixture.physics.collect_contact_events());
            }
        };
        move_all(6.0f);
        checked_steps(6);
        move_all(0.5f);
        checked_steps(6);
        CHECK(fixture.physics.stats().droppedContactEvents > droppedBefore);
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("regression - code sweep F063 events over the budget are the same for any worker count [parallel]") {
        // Sixty boxes land on the ground over several steps, with sixteen records a step.
        using recorded_event =
          std::tuple<u32, physics::contact_kind, u64, u64, u8, f32, f32, f32, f32, f32, f32, f32>;
        const auto run = [](core::jobs::job_system &jobs) {
            physics::physics_settings settings = awake_settings();
            settings.maxContactEventsPerStep = 16;
            physics_fixture fixture(jobs, settings);
            (void)fixture.spawn_ground();
            for (u32 index = 0; index < 60; ++index) {
                const f32 x = static_cast<f32>(index % 10) * 3.0f - 13.5f;
                const f32 z = static_cast<f32>(index / 10) * 3.0f - 7.5f;
                const f32 y = 0.5f + static_cast<f32>(index % 5) * 0.3f;
                (void)fixture.spawn_box(math::vec3(x, y, z));
            }
            testing::log_capture logs = {};
            std::vector<recorded_event> stream = {};
            for (u32 step = 0; step < 60; ++step) {
                fixture.run_step();
                for (const physics::contact_event &event : fixture.physics.contact_events()) {
                    stream.emplace_back(
                      step,
                      event.kind,
                      event.a.to_u64(),
                      event.b.to_u64(),
                      event.contactCount,
                      event.point.x,
                      event.point.y,
                      event.point.z,
                      event.normal.x,
                      event.normal.y,
                      event.normal.z,
                      event.impulse
                    );
                }
            }
            return stream;
        };
        core::jobs::job_system inlineJobs = {};
        const std::vector<recorded_event> expected = run(inlineJobs);
        core::jobs::job_system pool = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = parallel_worker_count();
        REQUIRE(pool.start(desc).has_value());
        const std::vector<recorded_event> actual = run(pool);
        pool.stop();
        CHECK(expected.size() > 60);
        CHECK(expected == actual);
    }

    TEST_CASE("regression - code sweep F063 a contact that starts and ends inside one fixed step reports both events") {
        // With several collision steps a bounce can be over before its fixed step is: the collect then holds
        // the pair's ADDED, PERSISTED and REMOVED records at once. Each sphere starts at another height, so
        // the bounces fall on every part of a fixed step.
        struct shot {
            f32 speed = 0.0f;
            f32 clearance = 0.0f;
            f32 stagger = 0.0f;
            bool continuous = false;
        };
        const std::array<shot, 2> shots = {{{4.0f, 0.6f, 0.0041f, false}, {30.0f, 2.0f, 0.031f, true}}};
        for (const shot &thrown : shots) {
            for (const u32 collisionSteps : {1u, 2u, 3u, 4u}) {
                CAPTURE(thrown.speed);
                CAPTURE(collisionSteps);
                core::jobs::job_system jobs = {};
                physics::physics_settings settings = awake_settings();
                settings.gravity = math::vec3(0.0f);
                settings.collisionSteps = collisionSteps;
                physics_fixture fixture(jobs, settings);
                (void)fixture.spawn_ground();
                std::array<ecs::entity, 40> spheres = {};
                for (u32 index = 0; index < spheres.size(); ++index) {
                    const f32 height = 0.5f + thrown.clearance + static_cast<f32>(index) * thrown.stagger;
                    const f32 x = static_cast<f32>(index) * 2.0f - 39.0f;
                    spheres[index] = fixture.create_at(math::vec3(x, height, 0.0f));
                    physics::rigid_body body = {};
                    body.linearDamping = 0.0f;
                    body.linearVelocity = math::vec3(0.0f, -thrown.speed, 0.0f);
                    if (thrown.continuous) {
                        body.flags = body.flags | physics::rigid_body_flags::CONTINUOUS_COLLISION;
                    }
                    CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(spheres[index], body));
                    CONJURE_REQUIRE_OK(fixture.world.add<physics::sphere_collider>(spheres[index]));
                    physics::physics_material bouncy = {};
                    bouncy.restitution = 0.5f;
                    CONJURE_REQUIRE_OK(fixture.world.add<physics::physics_material>(spheres[index], bouncy));
                }
                pair_ledger ledger = {};
                for (u32 step = 0; step < 40; ++step) {
                    fixture.run_step();
                    ledger.read(fixture.physics.contact_events());
                }
                const ecs::world &seen = fixture.world;
                for (u32 index = 0; index < spheres.size(); ++index) {
                    CAPTURE(index);
                    // The sphere has bounced: it moves up, clear of the ground.
                    const physics::rigid_body *body = seen.get<physics::rigid_body>(spheres[index]);
                    REQUIRE(body != nullptr);
                    REQUIRE(body->linearVelocity.y > 0.5f);
                    REQUIRE(fixture.position_of(spheres[index]).y > 1.0f);
                    const pair_ledger::entry pair = ledger.of(spheres[index]);
                    CHECK(pair.enters == 1);
                    CHECK(pair.exits == 1);
                }
                CHECK(fixture.physics.stats().droppedContactEvents == 0);
            }
        }
    }

    TEST_CASE("regression - code sweep F063 a pair that enters a full table late keeps the part it had before") {
        // Room for four pairs and four events. A body of two parts has one part inside a trigger while the
        // table is full, so the pair waits. Its second part enters in the step in which the table gets room:
        // the pair is reported with two parts inside, and must not leave while one of them still is.
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = awake_settings();
        settings.gravity = math::vec3(0.0f);
        settings.maxContactEventsPerStep = 4;
        settings.maxBodyPairs = 4;
        physics_fixture fixture(jobs, settings);
        (void)fixture.spawn_ground();
        std::array<ecs::entity, 4> boxes = {};
        for (u32 index = 0; index < boxes.size(); ++index) {
            boxes[index] = fixture.spawn_box(math::vec3(static_cast<f32>(index) * 2.0f - 3.0f, 0.5f, 0.0f));
        }
        // The trigger spans x 28 to 32. The probe's box part is at its origin, its sphere part 3 m along x.
        const math::vec3 zoneHalfExtents = math::vec3(2.0f, 1.0f, 1.0f);
        const ecs::entity zone = fixture.spawn_static_trigger(math::vec3(30.0f, 5.0f, 0.0f), zoneHalfExtents);
        const ecs::entity probe = fixture.create_at(math::vec3(31.5f, 20.0f, 0.0f));
        CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(probe));
        physics::box_collider boxPart = {};
        boxPart.halfExtents = math::vec3(0.25f);
        CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(probe, boxPart));
        physics::sphere_collider spherePart = {};
        spherePart.radius = 0.25f;
        spherePart.offset = math::vec3(3.0f, 0.0f, 0.0f);
        CONJURE_REQUIRE_OK(fixture.world.add<physics::sphere_collider>(probe, spherePart));
        const auto move_probe = [&](f32 x, f32 y) {
            scene::local_transform *local = fixture.world.get<scene::local_transform>(probe);
            REQUIRE(local != nullptr);
            local->position = math::vec3(x, y, 0.0f);
        };
        u32 zoneEnters = 0;
        u32 zoneExits = 0;
        const auto run = [&](u32 steps) {
            for (u32 step = 0; step < steps; ++step) {
                fixture.run_step();
                for (const physics::contact_event &event : fixture.physics.contact_events()) {
                    if (!involves(event, zone, probe)) {
                        continue;
                    }
                    if (event.kind == physics::contact_kind::TRIGGER_ENTER) {
                        // There was no row for the probe during steps 4 to 6. It first fits in step 7.
                        CHECK(event.stepEnd == 7);
                    }
                    zoneEnters += event.kind == physics::contact_kind::TRIGGER_ENTER ? 1u : 0u;
                    zoneExits += event.kind == physics::contact_kind::TRIGGER_EXIT ? 1u : 0u;
                }
            }
        };
        run(3);
        // The box part enters the zone: the table holds the four pairs of the ground, so nothing is reported.
        move_probe(31.5f, 5.0f);
        run(3);
        REQUIRE(zoneEnters == 0);
        // One box leaves the ground and the sphere part enters the zone, in one step.
        move_to_height(fixture, boxes[0], 30.0f);
        move_probe(28.6f, 5.0f);
        run(1);
        CHECK(zoneEnters == 1);
        move_to_height(fixture, boxes[1], 30.0f);
        run(4);
        // Only the sphere part leaves.
        move_probe(31.5f, 5.0f);
        run(4);
        CHECK(zoneEnters == 1);
        CHECK(zoneExits == 0);
        // The box part leaves too.
        move_probe(31.5f, 20.0f);
        run(4);
        CHECK(zoneEnters == 1);
        CHECK(zoneExits == 1);
    }

    TEST_CASE("regression - code sweep F063 more touching pairs than maxBodyPairs are still reported") {
        // Jolt keeps body pairs past maxBodyPairs (they share one store with the contact manifolds), so
        // the table of reported pairs must not be the smaller for a low maxBodyPairs.
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = awake_settings();
        settings.gravity = math::vec3(0.0f);
        settings.maxBodyPairs = 8;
        physics_fixture fixture(jobs, settings);
        (void)fixture.spawn_ground();
        std::array<ecs::entity, 24> boxes = {};
        for (u32 index = 0; index < boxes.size(); ++index) {
            boxes[index] = fixture.spawn_box(math::vec3(static_cast<f32>(index) * 2.0f - 23.0f, 0.5f, 0.0f));
        }
        testing::log_capture logs = {};
        pair_ledger ledger = {};
        for (u32 step = 0; step < 6; ++step) {
            fixture.run_step();
            ledger.read(fixture.physics.contact_events());
        }
        for (u32 index = 0; index < boxes.size(); ++index) {
            CAPTURE(index);
            CHECK(ledger.of(boxes[index]).enters == 1);
        }
        CHECK(ledger.open_count() == 24);
        CHECK(fixture.physics.stats().droppedContactEvents == 0);
        CHECK(fixture.physics.stats().updateErrors == 0);
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("regression - code sweep F063 a pair that ends in a step leaves the pairs after it their own state") {
        // The table of reported pairs is small and three quarters full here, so its entries share probe runs,
        // and a pair that ends moves the entries behind it. Each step some boxes leave their ground and their
        // trigger while others come back. A box that stays put still gets its one STAY, and no trigger pair
        // gets one: a pair read from where it was before the table changed would take another pair's state.
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = awake_settings();
        settings.gravity = math::vec3(0.0f);
        settings.maxBodyPairs = 8;
        settings.maxContactEventsPerStep = 56;   // the table: 64 slots for the 48 pairs of this scene
        physics_fixture fixture(jobs, settings);
        const ecs::entity ground = fixture.spawn_ground();
        constexpr u32 BOXES = 24;
        std::array<ecs::entity, BOXES> boxes = {};
        std::array<bool, BOXES> down = {};
        for (u32 index = 0; index < BOXES; ++index) {
            const math::vec3 position(static_cast<f32>(index) * 2.0f - 23.0f, 0.5f, 0.0f);
            boxes[index] = fixture.spawn_box(position);
            (void)fixture.spawn_static_trigger(position, math::vec3(0.6f));
            down[index] = true;
        }
        // std::minmax returns references: the pair is copied before the two ids go out of scope.
        const auto ground_pair = [&](u32 index) -> std::pair<u64, u64> {
            return std::minmax(ground.to_u64(), boxes[index].to_u64());
        };
        testing::log_capture logs = {};
        pair_ledger ledger = {};
        u32 random = 12345;
        u32 stays = 0;
        u32 moves = 0;
        for (u32 step = 0; step < 120; ++step) {
            // The first steps let every pair begin; after that about a quarter of the boxes change place.
            std::array<bool, BOXES> moved = {};
            std::array<bool, BOXES> wasOpen = {};
            for (u32 index = 0; index < BOXES; ++index) {
                wasOpen[index] = ledger.pairs[ground_pair(index)].open;
                random = random * 1664525u + 1013904223u;
                if (step < 2 || (random >> 24) % 4 != 0) {
                    continue;
                }
                down[index] = !down[index];
                moved[index] = true;
                ++moves;
                move_to_height(fixture, boxes[index], down[index] ? 0.5f : 5.0f);
            }
            fixture.run_step();
            const std::span<const physics::contact_event> events = fixture.physics.contact_events();
            ledger.read(events);
            std::array<u32, BOXES> stayCount = {};
            for (const physics::contact_event &event : events) {
                const bool withGround = event.a == ground || event.b == ground;
                const bool triggerKind = event.kind == physics::contact_kind::TRIGGER_ENTER
                                         || event.kind == physics::contact_kind::TRIGGER_EXIT;
                CAPTURE(step);
                CAPTURE(physics::to_string(event.kind));
                CHECK(withGround != triggerKind);
                if (event.kind != physics::contact_kind::STAY) {
                    continue;
                }
                const ecs::entity box = event.a == ground ? event.b : event.a;
                const auto found = std::find(boxes.begin(), boxes.end(), box);
                REQUIRE(found != boxes.end());
                ++stayCount[static_cast<usize>(found - boxes.begin())];
            }
            for (u32 index = 0; index < BOXES; ++index) {
                if (wasOpen[index] && !moved[index]) {
                    CAPTURE(step);
                    CAPTURE(index);
                    CHECK(stayCount[index] == 1);
                    stays += stayCount[index];
                }
            }
        }
        REQUIRE(moves > 500);
        REQUIRE(stays > 500);
        for (u32 index = 0; index < BOXES; ++index) {
            if (down[index]) {
                move_to_height(fixture, boxes[index], 5.0f);
            }
        }
        for (u32 step = 0; step < 2; ++step) {
            fixture.run_step();
            ledger.read(fixture.physics.contact_events());
        }
        CHECK(ledger.pairs.size() == 2 * BOXES);
        CHECK(ledger.open_count() == 0);
        for (const auto &pair : ledger.pairs) {
            CAPTURE(pair.first.first);
            CAPTURE(pair.first.second);
            CHECK(pair.second.enters >= 1);
            CHECK(pair.second.enters == pair.second.exits);
        }
        CHECK(fixture.physics.stats().droppedContactEvents == 0);
        CHECK(fixture.physics.stats().updateErrors == 0);
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("regression - code sweep F063 exits that wait for room warn once a step and are all counted") {
        // Twelve bodies enter a trigger four at a time, which the budget of four holds. All twelve are
        // destroyed at once: their exits leave four a step.
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = awake_settings();
        settings.gravity = math::vec3(0.0f);
        settings.maxContactEventsPerStep = 4;
        physics_fixture fixture(jobs, settings);
        (void)fixture.spawn_static_trigger(math::vec3(0.0f, 0.5f, 0.0f), math::vec3(40.0f, 1.0f, 2.0f));
        testing::log_capture logs = {};
        std::array<ecs::entity, 12> boxes = {};
        trigger_tally tally = {};
        for (u32 index = 0; index < boxes.size(); ++index) {
            boxes[index] = fixture.spawn_box(math::vec3(static_cast<f32>(index) * 1.5f - 9.0f, 0.5f, 0.0f));
            if (index % 4 == 3) {
                tally.run(fixture, 2);
            }
        }
        REQUIRE(tally.enters == 12);
        REQUIRE(fixture.physics.stats().droppedContactEvents == 0);
        REQUIRE(logs.count(core::log_level::WARN) == 0);
        for (const ecs::entity box : boxes) {
            CONJURE_REQUIRE_OK(fixture.world.destroy_entity(box));
        }
        // Eight exits wait after the first step, four after the second. The first step also counts eight
        // of the twelve REMOVED records Jolt made for the destroyed bodies, which the budget of four cut.
        tally.run(fixture, 1);
        CHECK(tally.exits == 4);
        CHECK(fixture.physics.stats().droppedContactEvents == 8 + 8);
        CHECK(warnings_with(logs, "contact event buffer full") == 1);
        tally.run(fixture, 1);
        CHECK(tally.exits == 8);
        CHECK(fixture.physics.stats().droppedContactEvents == 8 + 8 + 4);
        CHECK(warnings_with(logs, "contact event buffer full") == 2);
        tally.run(fixture, 2);
        CHECK(tally.exits == 12);
        CHECK(fixture.physics.stats().droppedContactEvents == 8 + 8 + 4);
        CHECK(warnings_with(logs, "contact event buffer full") == 2);
    }

    TEST_CASE("regression - code sweep F063 contacts over the budget are repaired with several collision steps") {
        // The repair asks Jolt whether a pair still touches when a fixed step has more than one collision
        // step. Ten contacts with four events a step: started, ended and started again.
        for (const u32 collisionSteps : {2u, 3u, 4u}) {
            CAPTURE(collisionSteps);
            core::jobs::job_system jobs = {};
            physics::physics_settings settings = awake_settings();
            settings.gravity = math::vec3(0.0f);
            settings.maxContactEventsPerStep = 4;
            settings.collisionSteps = collisionSteps;
            physics_fixture fixture(jobs, settings);
            (void)fixture.spawn_ground();
            std::array<ecs::entity, 10> boxes = {};
            for (u32 index = 0; index < boxes.size(); ++index) {
                boxes[index] = fixture.spawn_box(math::vec3(static_cast<f32>(index) * 2.0f - 9.0f, 0.5f, 0.0f));
            }
            pair_ledger ledger = {};
            const auto run = [&](u32 steps) {
                for (u32 step = 0; step < steps; ++step) {
                    fixture.run_step();
                    CHECK(fixture.physics.contact_events().size() <= 4);
                    ledger.read(fixture.physics.contact_events());
                }
            };
            const auto check = [&](u32 liftedEnters, u32 liftedExits, bool liftedOpen) {
                for (u32 index = 0; index < boxes.size(); ++index) {
                    CAPTURE(index);
                    const pair_ledger::entry pair = ledger.of(boxes[index]);
                    const bool lifted = index % 2 == 0;
                    CHECK(pair.enters == (lifted ? liftedEnters : 1u));
                    CHECK(pair.exits == (lifted ? liftedExits : 0u));
                    CHECK(pair.open == (lifted ? liftedOpen : true));
                }
            };
            run(8);
            check(1, 0, true);
            for (u32 index = 0; index < boxes.size(); index += 2) {
                move_to_height(fixture, boxes[index], 30.0f);
            }
            run(8);
            check(1, 1, false);
            for (u32 index = 0; index < boxes.size(); index += 2) {
                move_to_height(fixture, boxes[index], 0.5f);
            }
            run(8);
            check(2, 1, true);
            CONJURE_CHECK_OK(fixture.physics.validate());
        }
    }

    TEST_CASE("regression - code sweep F063 bounces over the budget leave no pair open with several collision steps") {
        // The bouncing spheres again, with room for 8 events a step. About sixteen bounces fall in one fixed
        // step, so the repair runs, and with several collision steps a bounce is over in the step that holds
        // its live records. Two rules are on trial. The repair asks Jolt whether such a pair goes on instead
        // of believing its live record, or the pair stays open for ever. And a contact that began in a step
        // that lost records and is over already still gets both its events, or the step reports next to none.
        for (const u32 collisionSteps : {2u, 3u, 4u}) {
            CAPTURE(collisionSteps);
            core::jobs::job_system jobs = {};
            physics::physics_settings settings = awake_settings();
            settings.gravity = math::vec3(0.0f);
            settings.maxContactEventsPerStep = 8;
            settings.collisionSteps = collisionSteps;
            physics_fixture fixture(jobs, settings);
            (void)fixture.spawn_ground();
            std::array<ecs::entity, 40> spheres = {};
            for (u32 index = 0; index < spheres.size(); ++index) {
                const f32 height = 1.1f + static_cast<f32>(index) * 0.0041f;
                const f32 x = static_cast<f32>(index) * 2.0f - 39.0f;
                spheres[index] = fixture.create_at(math::vec3(x, height, 0.0f));
                physics::rigid_body body = {};
                body.linearDamping = 0.0f;
                body.linearVelocity = math::vec3(0.0f, -4.0f, 0.0f);
                CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(spheres[index], body));
                CONJURE_REQUIRE_OK(fixture.world.add<physics::sphere_collider>(spheres[index]));
                physics::physics_material bouncy = {};
                bouncy.restitution = 0.5f;
                CONJURE_REQUIRE_OK(fixture.world.add<physics::physics_material>(spheres[index], bouncy));
            }
            pair_ledger ledger = {};
            for (u32 step = 0; step < 40; ++step) {
                fixture.run_step();
                CHECK(fixture.physics.contact_events().size() <= 8);
                ledger.read(fixture.physics.contact_events());
            }
            const ecs::world &seen = fixture.world;
            u32 reported = 0;
            for (u32 index = 0; index < spheres.size(); ++index) {
                CAPTURE(index);
                // Every sphere has bounced and is in the air: no contact goes on.
                const physics::rigid_body *body = seen.get<physics::rigid_body>(spheres[index]);
                REQUIRE(body != nullptr);
                REQUIRE(body->linearVelocity.y > 0.5f);
                REQUIRE(fixture.position_of(spheres[index]).y > 1.0f);
                const pair_ledger::entry pair = ledger.of(spheres[index]);
                CHECK_FALSE(pair.open);
                CHECK(pair.enters == pair.exits);
                CHECK(pair.enters <= 1);
                reported += pair.enters;
            }
            // A step has room for four whole bounces, and the first one that overflows reports that many. With
            // the second rule broken the runs report one bounce or none.
            CHECK(reported >= 2);
            CONJURE_CHECK_OK(fixture.physics.validate());
        }
    }

    TEST_CASE("regression - code sweep F063 a full slot keeps the records that rank first in any arrival order") {
        const auto kept = [](std::span<const u32> order) {
            physics::contact_collector collector = {};
            collector.init(1, 3, false);
            for (const u32 body : order) {
                collector.OnContactRemoved({JPH::BodyID(body), {}, JPH::BodyID(body + 100), {}});
            }
            CHECK(collector.budget_drop_count() == order.size() - 3);
            CHECK(collector.transition_drop_count() == order.size() - 3);
            // The merge hands them over in rank order, not in the order the slot holds them.
            std::vector<physics::raw_contact> merged = {};
            merged.reserve(3);
            collector.merge_into(merged);
            CHECK(collector.budget_drop_count() == order.size() - 3);
            std::vector<u32> bodies = {};
            for (const physics::raw_contact &contact : merged) {
                bodies.push_back(contact.bodyA);
            }
            return bodies;
        };
        const std::array<u32, 6> ascending = {1, 2, 3, 4, 5, 6};
        const std::array<u32, 6> descending = {6, 5, 4, 3, 2, 1};
        const std::array<u32, 6> mixed = {4, 1, 6, 2, 5, 3};
        const std::vector<u32> first = {1, 2, 3};
        CHECK(kept(ascending) == first);
        CHECK(kept(descending) == first);
        CHECK(kept(mixed) == first);
    }

    TEST_CASE("regression - code sweep F063 the merge keeps the records that rank first across slots [parallel]") {
        // Sixty-four records, reported by whichever thread takes each, and room for five: the same five in
        // the same order every time.
        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = parallel_worker_count();
        REQUIRE(jobs.start(desc).has_value());
        constexpr usize RECORD_COUNT = 64;
        constexpr u32 CAPACITY = 5;
        for (u32 round = 0; round < 16; ++round) {
            CAPTURE(round);
            physics::contact_collector collector = {};
            collector.init(jobs.parallel_slot_count(RECORD_COUNT, 1), CAPACITY, false);
            jobs.parallel_for_slots(RECORD_COUNT, 1, [&](usize begin, usize end, u32) {
                for (usize index = begin; index < end; ++index) {
                    const u32 body = static_cast<u32>(RECORD_COUNT - index);
                    collector.OnContactRemoved({JPH::BodyID(body), {}, JPH::BodyID(body + 1000), {}});
                }
            });
            std::vector<physics::raw_contact> merged = {};
            merged.reserve(CAPACITY);
            collector.merge_into(merged);
            REQUIRE(merged.size() == CAPACITY);
            for (u32 index = 0; index < CAPACITY; ++index) {
                CHECK(merged[index].bodyA == index + 1);
            }
            CHECK(collector.budget_drop_count() == RECORD_COUNT - CAPACITY);
            CHECK(collector.transition_drop_count() == RECORD_COUNT - CAPACITY);
        }
        jobs.stop();
    }

    TEST_CASE("regression - code sweep F063 records that start or end a contact rank before the ones that go on") {
        physics::raw_contact removed = {};
        removed.bodyA = 900;
        removed.bodyB = 901;
        removed.kind = physics::raw_contact_kind::REMOVED;
        physics::raw_contact stay = {};
        stay.bodyA = 1;
        stay.bodyB = 2;
        stay.kind = physics::raw_contact_kind::PERSISTED;
        stay.rank = physics::raw_contact_rank::STAY;
        CHECK(physics::ranks_before(removed, stay, 0));
        CHECK_FALSE(physics::ranks_before(stay, removed, 0));
        // Two records that are the same: neither is before the other.
        CHECK_FALSE(physics::ranks_before(stay, stay, 7));
        physics::raw_contact added = removed;
        added.kind = physics::raw_contact_kind::ADDED;
        CHECK(physics::ranks_before(added, removed, 0) != physics::ranks_before(removed, added, 0));

        // Which stay ranks first changes with the step, so a short budget does not always serve the same pairs.
        std::set<u32> winners = {};
        for (u64 salt = 1; salt <= 64; ++salt) {
            physics::raw_contact best = stay;
            for (u32 body = 2; body <= 16; ++body) {
                physics::raw_contact other = stay;
                other.bodyA = body;
                other.bodyB = body + 1;
                if (physics::ranks_before(other, best, salt)) {
                    best = other;
                }
            }
            winners.insert(best.bodyA);
        }
        CHECK(winners.size() > 8);
    }
}
