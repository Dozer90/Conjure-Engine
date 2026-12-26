#include "conjure/testing/doctest.h"
#include "physics_test_fixture.h"

#include "conjure/core/json/document.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/math.h"
#include "conjure/ecs/serialization.h"
#include "conjure/physics/components.h"

#include <algorithm>
#include <cmath>
#include <type_traits>

using namespace conjure;
using namespace physics_test;

TEST_SUITE("physics/joints") {

    TEST_CASE("joint - a switchable reflected hinge round trips without solver state") {
        static_assert(std::is_trivially_copyable_v<physics::joint>);
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        const auto id = fixture.registry.id_of<physics::joint>();
        REQUIRE(id.is_valid());
        CHECK(fixture.registry.info(id).is_switchable());
        const auto a = fixture.create_at(math::vec3(0.0f));
        const auto b = fixture.create_at(math::vec3(0.0f));
        physics::joint hinge = {};
        CHECK(hinge.axis == math::vec3(0.0f, 1.0f, 0.0f));
        hinge.anchor.x = -0.5f;
        hinge.axis = math::vec3(1.0f, 0.0f, 0.0f);
        CONJURE_REQUIRE_OK(fixture.world.add<physics::joint>(a, hinge));
        CONJURE_REQUIRE_OK(fixture.world.add<physics::joint>(b));
        core::json::writer out = {};
        CONJURE_REQUIRE_OK(ecs::component_to_json(fixture.world, a, id, out));
        const auto doc = core::json::document::parse(out.finish());
        CONJURE_REQUIRE_OK(doc);
        CONJURE_REQUIRE_OK(ecs::component_from_json(fixture.world, b, id, doc.value().root()));
        CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.world.get<physics::joint>(b)) == hinge);
    }

    TEST_CASE("joint - attach finds existing hinges and shape rebuilds keep the original pivot") {
        for_each_job_mode([](core::jobs::job_system &jobs) {
            physics_fixture f(jobs);
            f.physics.detach();
            const auto door = f.spawn_box(math::vec3(0.0f));
            CONJURE_REQUIRE_OK(f.world.add<physics::joint>(door));
            CONJURE_REQUIRE_OK(f.physics.attach(f.world));
            f.run_steps(30);
            CHECK(glm::length(f.position_of(door)) < 0.01f);
            math::transform raised = {};
            raised.position.y = 0.5f;
            CONJURE_REQUIRE_OK(f.physics.teleport(door, raised));
            f.physics.push_transforms(STEP);
            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(door)).offset.x = 0.3f;
            f.run_steps(60);
            CHECK(glm::length(f.position_of(door)) < 0.01f);
        });
    }

    TEST_CASE("joint - hinge stops a door and spring tuning returns it to its original angle") {
        for_each_job_mode([](core::jobs::job_system &jobs) {
            physics_fixture f(jobs);
            const auto door = f.spawn_box(math::vec3(0.0f));
            physics::joint hinge = {};
            hinge.anchor.x = -0.5f;
            hinge.limits = true;
            hinge.minimumAngle = 0.0f;
            hinge.maximumAngle = 0.6f;
            CONJURE_REQUIRE_OK(f.world.add<physics::joint>(door, hinge));
            CONJURE_REQUIRE_OK(f.physics.add_impulse(door, math::vec3(0.0f, 0.0f, -2.0f)));
            f32 opened = 0.0f;
            for (int i = 0; i < 40; ++i) {
                f.run_step();
                opened = std::max(opened, -f.position_of(door).z);
            }
            CHECK(opened > 0.24f);
            CHECK(opened < 0.34f);
            REQUIRE(f.position_of(door).z < -0.15f);
            hinge.drive = physics::joint_drive::SPRING;
            CONJURE_REQUIRE_OK(f.world.set<physics::joint>(door, hinge));
            f.run_steps(120);
            CHECK(glm::length(f.position_of(door)) < 0.02f);
        });
    }

    TEST_CASE("joint - world hinge holds its scaled pivot and releases on switch off") {
        for_each_job_mode([](core::jobs::job_system &jobs) {
            physics_fixture f(jobs);
            const math::vec3 start(3.0f, 2.0f, 0.0f);
            const auto door = f.spawn_box(start);
            CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::local_transform>(door)).scale.x = 2.0f;
            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(door)).offset.x = 0.15f;
            physics::joint hinge = {};
            hinge.anchor.x = -0.5f;
            CONJURE_REQUIRE_OK(f.world.add<physics::joint>(door, hinge));
            CONJURE_REQUIRE_OK(f.physics.add_impulse(door, math::vec3(0.0f, 0.0f, -3.0f)));
            f.run_steps(20);
            const auto pose = f.physics.body_pose(door);
            REQUIRE(pose.has_value());
            const math::vec3 arm(-1.0f, 0.0f, 0.0f);
            CHECK(glm::length(pose->position + pose->rotation * arm - (start + arm)) < 0.025f);
            CHECK(pose->position.z < -0.1f);
            const auto id = f.registry.id_of<physics::joint>();
            CONJURE_REQUIRE_OK(f.world.set_component_enabled(door, id, false));
            f.run_steps(30);
            CHECK(f.position_of(door).y < 1.2f);
            CONJURE_REQUIRE_OK(f.world.set_component_enabled(door, id, true));
            const auto height = f.position_of(door).y;
            f.run_steps(20);
            CHECK(std::abs(f.position_of(door).y - height) < 0.04f);
        });
    }
}
