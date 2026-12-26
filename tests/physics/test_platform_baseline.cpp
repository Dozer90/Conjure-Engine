#include "conjure/testing/doctest.h"

#include "physics_test_fixture.h"

#include "conjure/core/hash.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/math.h"
#include "conjure/physics/character_controller.h"
#include "conjure/physics/components.h"
#include "conjure/physics/contact_events.h"

#include <cmath>
#include <span>
#include <vector>

using namespace conjure;
using namespace physics_test;

TEST_SUITE("physics/platform_baseline") {
    // Keep this file buildable against the pre-platform API. Compare the printed digest with the same test
    // on the parent build. World hashes include component registration and authored fields, so hash only physics.
    TEST_CASE("platform_baseline - unassisted contact, character, and pose bytes agree across job modes") {
        const auto simulate = [](core::jobs::job_system &jobs) {
            physics_fixture f(jobs);
            const auto deck = f.spawn_box(
              math::vec3(0.0f, -0.5f, 0.0f), physics::motion_type::KINEMATIC, math::vec3(10.0f, 0.5f, 6.0f)
            );
            const auto load = f.spawn_box(math::vec3(0.0f, 0.5f, 1.0f));
            physics::physics_material ice = {};
            ice.friction = 0.0f;
            CONJURE_REQUIRE_OK(f.world.add<physics::physics_material>(load, ice));
            const auto rider = f.spawn_character(math::vec3(0.0f, 0.0f, -1.0f));
            u64 digest = core::hash::FNV1A64_OFFSET_BASIS;
            const auto append = [&](const auto &value) {
                digest = core::hash::fnv1a64(std::as_bytes(std::span(&value, 1)), digest);
            };
            std::vector<u64> frames = {};
            bool touched = false;
            for (u32 step = 0; step < 210; ++step) {
                if (step == 60 || step == 90 || step == 120) {
                    const f32 speed = step == 60 ? 3.0f : (step == 90 ? -3.0f : 0.0f);
                    CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(deck, math::vec3(speed, 0.0f, 0.0f)));
                }
                if (step == 75) {
                    CONJURE_REQUIRE_OK(f.physics.character_move(rider, math::vec3(0.0f, 5.0f, 0.0f)));
                }
                f.run_step();
                for (const auto entity : {deck, load, rider}) {
                    const auto pose = f.physics.body_pose(entity);
                    REQUIRE(pose.has_value());
                    append(pose->position);
                    append(pose->rotation);
                }
                const auto &box = CONJURE_REQUIRE_NOT_NULL(f.world.get<const physics::rigid_body>(load));
                const auto &person = CONJURE_REQUIRE_NOT_NULL(f.world.get<const physics::character_controller>(rider));
                append(box.linearVelocity);
                append(box.angularVelocity);
                append(box.isSleeping);
                append(person.velocity);
                append(person.ground);
                append(person.groundEntity);
                for (const auto &event : f.physics.contact_events()) {
                    append(event);
                    touched = touched || event.a == load || event.b == load;
                }
                frames.push_back(digest);
                if (step == 74) {
                    CHECK(std::abs(box.linearVelocity.x) < 0.001f);
                    CHECK(f.position_of(rider).x > 0.7f);
                }
            }
            CHECK(touched);
            CHECK(f.physics.stats().droppedContactEvents == 0);
            CHECK(f.physics.stats().updateErrors == 0);
            MESSAGE("Unassisted moving ground = " << digest);
            return frames;
        };
        core::jobs::job_system inlineJobs = {};
        const auto expected = simulate(inlineJobs);
        core::jobs::job_system workers = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = parallel_worker_count();
        CONJURE_REQUIRE_OK(workers.start(desc));
        const auto parallel = simulate(workers);
        workers.stop();
        CHECK(parallel == expected);
    }
}
