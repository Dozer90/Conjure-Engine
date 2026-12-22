#pragma once

// The determinism scenarios. run_determinism_scenario is shared by tests/physics/test_determinism.cpp and the
// [slow] parallel case of tests/physics/slow/test_determinism_parallel.cpp: 200 boxes dropped onto the ground
// for 300 steps. run_wake_determinism_scenario is the one with sleeping on: bodies asleep on supports that
// are then changed or taken away. Either records every step as the bit pattern of every pose plus the step's
// contact events.

#include "conjure/testing/doctest.h"
#include "physics_test_fixture.h"

#include "conjure/core/math/transform.h"
#include "conjure/physics/components.h"
#include "conjure/physics/contact_events.h"
#include "conjure/scene/components.h"

#include <cstring>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace physics_test {

    /// <summary>
    /// The bit pattern of every body pose plus the step's events, recorded per step.
    /// </summary>
    struct step_record {
        std::vector<conjure::math::transform> poses = {};
        std::vector<conjure::physics::contact_event> events = {};

        [[nodiscard]] bool operator==(const step_record &other) const noexcept {
            if (poses.size() != other.poses.size() || events.size() != other.events.size()) {
                return false;
            }
            for (conjure::usize index = 0; index < poses.size(); ++index) {
                if (std::memcmp(&poses[index], &other.poses[index], sizeof(conjure::math::transform)) != 0) {
                    return false;
                }
            }
            for (conjure::usize index = 0; index < events.size(); ++index) {
                if (std::memcmp(&events[index], &other.events[index], sizeof(conjure::physics::contact_event)) != 0) {
                    return false;
                }
            }
            return true;
        }
    };

    /// <summary>
    /// Drops 200 boxes in a 20 x 10 grid for 300 steps and records every step.
    /// </summary>
    [[nodiscard]] inline std::vector<step_record> run_determinism_scenario(conjure::core::jobs::job_system &jobs) {
        conjure::physics::physics_settings settings = test_settings();
        settings.allowSleeping = false;
        physics_fixture fixture(jobs, settings);
        (void)fixture.spawn_ground();
        std::vector<conjure::ecs::entity> boxes = {};
        for (conjure::u32 index = 0; index < 200; ++index) {
            const conjure::f32 x = static_cast<conjure::f32>(index % 20) * 1.1f - 10.0f;
            const conjure::f32 y = 2.0f + static_cast<conjure::f32>(index / 20) * 1.1f;
            boxes.push_back(fixture.spawn_box(conjure::math::vec3(x, y, 0.0f)));
        }
        std::vector<step_record> records = {};
        records.reserve(300);
        for (conjure::u32 step = 0; step < 300; ++step) {
            fixture.run_step();
            step_record record = {};
            record.poses.reserve(boxes.size());
            for (const conjure::ecs::entity box : boxes) {
                const std::optional<conjure::math::transform> pose = fixture.physics.body_pose(box);
                REQUIRE(pose.has_value());
                record.poses.push_back(*pose);
            }
            const std::span<const conjure::physics::contact_event> events = fixture.physics.contact_events();
            record.events.assign(events.begin(), events.end());
            records.push_back(std::move(record));
        }
        REQUIRE(fixture.physics.body_count() == 201);
        return records;
    }

    /// <summary>
    /// Sleeping bodies woken by physics_world (#348): 24 stacks of two crates and 12 boxes on small static
    /// pads fall asleep, then their supports are destroyed, teleported, shrunk and made triggers a few at a
    /// time, while the boxes those leave falling land on what still sleeps. Every step from the first edit
    /// on is recorded.
    /// </summary>
    [[nodiscard]] inline std::vector<step_record> run_wake_determinism_scenario(conjure::core::jobs::job_system &jobs) {
        physics_fixture fixture(jobs);
        (void)fixture.spawn_ground();
        std::vector<conjure::ecs::entity> lower = {};
        std::vector<conjure::ecs::entity> upper = {};
        for (conjure::u32 index = 0; index < 24; ++index) {
            const conjure::f32 x = static_cast<conjure::f32>(index % 8) * 1.05f - 4.0f;
            const conjure::f32 z = static_cast<conjure::f32>(index / 8) * 1.05f;
            lower.push_back(fixture.spawn_box(conjure::math::vec3(x, 0.5f, z)));
            upper.push_back(fixture.spawn_box(conjure::math::vec3(x, 1.5f, z)));
        }
        std::vector<conjure::ecs::entity> pads = {};
        std::vector<conjure::ecs::entity> padded = {};
        for (conjure::u32 index = 0; index < 12; ++index) {
            const conjure::f32 x = static_cast<conjure::f32>(index) * 1.05f - 6.0f;
            pads.push_back(fixture.spawn_box(
              conjure::math::vec3(x, 3.0f, 0.0f),
              conjure::physics::motion_type::STATIC,
              conjure::math::vec3(0.5f, 0.1f, 0.5f)
            ));
            padded.push_back(fixture.spawn_box(conjure::math::vec3(x, 3.6f, 0.0f)));
        }
        for (conjure::u32 step = 0; step < 600; ++step) {
            fixture.run_step();
            bool allAsleep = true;
            for (const conjure::ecs::entity box : upper) {
                allAsleep = allAsleep && fixture.settled(box);
            }
            for (const conjure::ecs::entity box : padded) {
                allAsleep = allAsleep && fixture.settled(box);
            }
            if (allAsleep) {
                break;
            }
        }
        for (const conjure::ecs::entity box : upper) {
            REQUIRE(fixture.settled(box));
        }
        for (const conjure::ecs::entity box : padded) {
            REQUIRE(fixture.settled(box));
        }

        std::vector<step_record> records = {};
        records.reserve(180);
        for (conjure::u32 step = 0; step < 180; ++step) {
            if (step % 10 == 0) {
                // Four supports change in the same push: their neighbours are woken together.
                const conjure::u32 round = step / 10;
                if (round < 6) {
                    const conjure::u32 first = round * 4;
                    CONJURE_REQUIRE_OK(fixture.world.destroy_entity(lower[first]));
                    conjure::math::transform away = {};
                    away.position = conjure::math::vec3(40.0f + static_cast<conjure::f32>(round), 0.5f, 20.0f);
                    CONJURE_REQUIRE_OK(fixture.physics.teleport(lower[first + 1], away));
                    conjure::physics::box_collider *shrunk =
                      fixture.world.get<conjure::physics::box_collider>(lower[first + 2]);
                    REQUIRE(shrunk != nullptr);
                    shrunk->halfExtents = conjure::math::vec3(0.2f);
                    conjure::physics::box_collider *opened =
                      fixture.world.get<conjure::physics::box_collider>(lower[first + 3]);
                    REQUIRE(opened != nullptr);
                    opened->isTrigger = true;
                }
                if (round < 12) {
                    if (round % 2 == 0) {
                        CONJURE_REQUIRE_OK(fixture.world.destroy_entity(pads[round]));
                    } else {
                        conjure::scene::local_transform *local =
                          fixture.world.get<conjure::scene::local_transform>(pads[round]);
                        REQUIRE(local != nullptr);
                        local->position.z += 30.0f;
                    }
                }
            }
            fixture.run_step();
            step_record record = {};
            for (const std::vector<conjure::ecs::entity> *group : {&lower, &upper, &padded}) {
                for (const conjure::ecs::entity box : *group) {
                    if (!fixture.world.is_alive(box)) {
                        continue;
                    }
                    const std::optional<conjure::math::transform> pose = fixture.physics.body_pose(box);
                    REQUIRE(pose.has_value());
                    record.poses.push_back(*pose);
                }
            }
            const std::span<const conjure::physics::contact_event> events = fixture.physics.contact_events();
            record.events.assign(events.begin(), events.end());
            records.push_back(std::move(record));
        }
        // The scenario is only worth comparing if the sleepers did fall: none hangs where it slept.
        for (conjure::u32 index = 0; index < 24; ++index) {
            CAPTURE(index);
            CHECK(fixture.position_of(upper[index]).y < 1.25f);
        }
        for (conjure::u32 index = 0; index < 12; ++index) {
            CAPTURE(index);
            CHECK(fixture.position_of(padded[index]).y < 3.0f);
        }
        return records;
    }
}
