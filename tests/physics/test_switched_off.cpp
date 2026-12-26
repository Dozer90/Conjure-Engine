#include "conjure/testing/doctest.h"
#include "determinism_scenario.h"
#include "drawn_poses.h"
#include "physics_test_fixture.h"

#include "conjure/core/math/ray.h"
#include "conjure/core/math/transform.h"
#include "conjure/ecs/command_buffer.h"
#include "conjure/physics/components.h"
#include "conjure/physics/contact_events.h"
#include "conjure/physics/queries.h"
#include "conjure/scene/components.h"
#include "conjure/scene/scene.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <optional>
#include <span>
#include <utility>
#include <vector>

using namespace conjure;
using namespace physics_test;

// A physics component that is switched off is to physics as if the entity did not have it
// (component_flags::SWITCHABLE): what a body, its colliders, its material and a character do while they are off,
// and that they go on from the values they kept. An entity that is off, disabled or under a disabled parent, has
// all of them switched off (#428). The mesh_collider that is solid only while the rigid_body is off
// needs an asset and is in test_collision_mesh_asset.cpp.

namespace {

    /// <summary>
    /// Switches the entity's component on or off, as game code does it.
    /// </summary>
    template <typename ComponentType>
    void enable(physics_fixture &fixture, ecs::entity target, bool enabled) {
        CONJURE_REQUIRE_OK(
          fixture.world.set_component_enabled(target, fixture.registry.id_of<ComponentType>(), enabled)
        );
    }

    /// <summary>
    /// Settings in which a body moves by its velocity alone and never falls asleep.
    /// </summary>
    [[nodiscard]] physics::physics_settings weightless_settings() {
        physics::physics_settings settings = test_settings();
        settings.gravity = math::vec3(0.0f);
        settings.allowSleeping = false;
        return settings;
    }

    /// <summary>
    /// A box that moves at 'velocity' and is not slowed down.
    /// </summary>
    [[nodiscard]] ecs::entity spawn_moving_box(
      physics_fixture &fixture,
      const math::vec3 &position,
      const math::vec3 &velocity
    ) {
        const ecs::entity box = fixture.spawn_box(position);
        physics::rigid_body *body = fixture.world.get<physics::rigid_body>(box);
        REQUIRE(body != nullptr);
        body->linearVelocity = velocity;
        body->linearDamping = 0.0f;
        return box;
    }

    /// <summary>
    /// The entity that a ray straight down through (x, z) hits first; null when it hits none.
    /// </summary>
    [[nodiscard]] ecs::entity hit_from_above(
      const physics_fixture &fixture,
      f32 x,
      const physics::query_filter &filter = {}
    ) {
        math::ray down = {};
        down.origin = math::vec3(x, 50.0f, 0.0f);
        down.direction = math::vec3(0.0f, -1.0f, 0.0f);
        const std::optional<physics::raycast_hit> hit = fixture.physics.raycast(down, 100.0f, filter);
        return hit.has_value() ? hit->entity : ecs::NULL_ENTITY;
    }

    [[nodiscard]] math::vec3 stored_velocity(const physics_fixture &fixture, ecs::entity target) {
        const physics::rigid_body *body = fixture.world.get<physics::rigid_body>(target);
        REQUIRE(body != nullptr);
        return body->linearVelocity;
    }

    /// <summary>
    /// A physics_fixture with the scene over its world, and one entity under a parent. The cases switch either
    /// of the two.
    /// </summary>
    struct family {
        drawn_poses stage;   // no default: bound to the fixture
        ecs::entity holder = {};
        ecs::entity member = {};

        explicit family(physics_fixture &fixture) :
            stage(fixture),
            holder(stage.create_at(math::vec3(0.0f))),
            member(stage.create_at(math::vec3(0.0f))) {
            CONJURE_REQUIRE_OK(stage.scene.set_parent(member, holder));
        }

        /// <summary>
        /// Enables or disables the entity itself or, with 'throughParent', its parent.
        /// </summary>
        void enable_entity(bool throughParent, bool enabled) {
            CONJURE_REQUIRE_OK(stage.scene.set_enabled(throughParent ? holder : member, enabled));
        }
    };

    /// <summary>
    /// Gives the entity a box and a body that moves at 'velocity' and is not slowed down.
    /// </summary>
    void add_moving_box(physics_fixture &fixture, ecs::entity target, const math::vec3 &velocity) {
        physics::rigid_body body = {};
        body.linearVelocity = velocity;
        body.linearDamping = 0.0f;
        CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(target, body));
        CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(target));
    }
}

TEST_SUITE("physics/switched_off") {

    TEST_CASE("switched off - a moving body stands still and stays solid, on again it goes on with its speed") {
        for_each_job_mode([](core::jobs::job_system &jobs) {
            physics_fixture fixture(jobs, weightless_settings());
            const ecs::entity box = spawn_moving_box(fixture, math::vec3(0.0f), math::vec3(2.0f, 0.0f, 0.0f));
            fixture.run_steps(30);
            const math::vec3 stopped = fixture.transform_position(box);
            REQUIRE(stopped.x > 0.9f);

            enable<physics::rigid_body>(fixture, box, false);
            fixture.run_steps(30);
            CHECK(fixture.transform_position(box) == stopped);
            CHECK(fixture.position_of(box) == stopped);
            CHECK(fixture.physics.body_count() == 1);
            CHECK(hit_from_above(fixture, stopped.x) == box);
            // Solid as a static body is: a query that leaves those out does not find it.
            physics::query_filter movingOnly = {};
            movingOnly.includeStatic = false;
            CHECK(hit_from_above(fixture, stopped.x, movingOnly).is_null());
            // It is drawn at its transform, no longer between two steps, and keeps its speed.
            CHECK_FALSE(fixture.world.has<scene::interpolated_transform>(box));
            CHECK(stored_velocity(fixture, box).x == doctest::Approx(2.0f));

            enable<physics::rigid_body>(fixture, box, true);
            fixture.run_steps(30);
            CHECK(fixture.transform_position(box).x == doctest::Approx(stopped.x + 1.0f).epsilon(0.01));
            CHECK(fixture.physics.body_count() == 1);
            CHECK(fixture.world.has<scene::interpolated_transform>(box));
            CHECK(hit_from_above(fixture, fixture.transform_position(box).x, movingOnly) == box);
        });
    }

    TEST_CASE("switched off - a body that is off is moved by its transform and goes on from there") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs, weightless_settings());
        const ecs::entity box = spawn_moving_box(fixture, math::vec3(0.0f), math::vec3(2.0f, 0.0f, 0.0f));
        fixture.run_steps(5);
        enable<physics::rigid_body>(fixture, box, false);
        fixture.run_step();
        scene::local_transform *local = fixture.world.get<scene::local_transform>(box);
        REQUIRE(local != nullptr);
        local->position = math::vec3(20.0f, 0.0f, 0.0f);
        fixture.run_step();
        CHECK(hit_from_above(fixture, 20.0f) == box);
        enable<physics::rigid_body>(fixture, box, true);
        fixture.run_steps(30);
        CHECK(fixture.transform_position(box).x == doctest::Approx(21.0f).epsilon(0.01));
    }

    TEST_CASE("switched off - a rigid_body that is off and has no collider makes no body and waits for none") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        const ecs::entity prop = fixture.create_at(math::vec3(0.0f));
        CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(prop));
        fixture.run_step();
        // On, it waits for a collider.
        REQUIRE(fixture.physics.stats().bodiesWithoutShape == 1);
        enable<physics::rigid_body>(fixture, prop, false);
        fixture.run_step();
        CHECK_FALSE(fixture.physics.has_body(prop));
        CHECK(fixture.physics.stats().bodiesWithoutShape == 0);
        CHECK_FALSE(fixture.world.has<scene::interpolated_transform>(prop));
        // A collider that arrives meanwhile is solid where the object is; on again, the body is a moving one.
        CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(prop));
        fixture.run_steps(10);
        CHECK(fixture.physics.has_body(prop));
        CHECK(fixture.transform_position(prop) == math::vec3(0.0f));
        enable<physics::rigid_body>(fixture, prop, true);
        fixture.run_steps(10);
        CHECK(fixture.transform_position(prop).y < -0.05f);
    }

    TEST_CASE("switched off - only the colliders that are on are hit, and the others keep taking changes") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        bool withRigidBody = false;
        SUBCASE("beside a rigid_body") {
            withRigidBody = true;
        }
        SUBCASE("on their own") {
        }
        const ecs::entity prop = fixture.create_at(math::vec3(0.0f));
        if (withRigidBody) {
            physics::rigid_body body = {};
            body.motionType = physics::motion_type::STATIC;
            CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(prop, body));
        }
        CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(prop));
        physics::sphere_collider ball = {};
        ball.offset = math::vec3(5.0f, 0.0f, 0.0f);
        CONJURE_REQUIRE_OK(fixture.world.add<physics::sphere_collider>(prop, ball));
        fixture.run_step();
        REQUIRE(hit_from_above(fixture, 0.0f) == prop);
        REQUIRE(hit_from_above(fixture, 5.0f) == prop);

        enable<physics::box_collider>(fixture, prop, false);
        fixture.run_step();
        CHECK(hit_from_above(fixture, 0.0f).is_null());
        CHECK(hit_from_above(fixture, 5.0f) == prop);

        // The sphere comes after the box in the order the push looks at them, and still arrives.
        CHECK(hit_from_above(fixture, 5.8f).is_null());
        physics::sphere_collider *sphere = fixture.world.get<physics::sphere_collider>(prop);
        REQUIRE(sphere != nullptr);
        sphere->radius = 1.0f;
        fixture.run_step();
        CHECK(hit_from_above(fixture, 5.8f) == prop);

        // What is written into the box shows when it is on again.
        physics::box_collider *box = fixture.world.get<physics::box_collider>(prop);
        REQUIRE(box != nullptr);
        box->halfExtents = math::vec3(2.0f);
        fixture.run_step();
        CHECK(hit_from_above(fixture, 1.5f).is_null());
        enable<physics::box_collider>(fixture, prop, true);
        fixture.run_step();
        CHECK(hit_from_above(fixture, 1.5f) == prop);
        CHECK(fixture.physics.body_count() == 1);

        // The last one off: no body. One on again: a body.
        enable<physics::box_collider>(fixture, prop, false);
        enable<physics::sphere_collider>(fixture, prop, false);
        fixture.run_step();
        CHECK_FALSE(fixture.physics.has_body(prop));
        CHECK(fixture.physics.body_count() == 0);
        enable<physics::sphere_collider>(fixture, prop, true);
        fixture.run_step();
        CHECK(fixture.physics.has_body(prop));
        CHECK(hit_from_above(fixture, 0.0f).is_null());
        CHECK(hit_from_above(fixture, 5.0f) == prop);
    }

    TEST_CASE("switched off - a trigger that is switched off ends with EXIT and starts with ENTER") {
        core::jobs::job_system jobs = {};
        bool withRigidBody = false;
        SUBCASE("beside a rigid_body") {
            withRigidBody = true;
        }
        SUBCASE("on its own") {
        }
        physics_fixture fixture(jobs, weightless_settings());
        const ecs::entity volume = fixture.spawn_static_trigger(math::vec3(0.0f), math::vec3(2.0f), withRigidBody);
        const ecs::entity box = fixture.spawn_box(math::vec3(0.0f));
        trigger_tally tally = {};
        tally.trigger = volume;
        tally.other = box;
        tally.run(fixture, 5);
        REQUIRE(tally.enters == 1);
        REQUIRE(tally.exits == 0);
        enable<physics::box_collider>(fixture, volume, false);
        tally.run(fixture, 5);
        CHECK(tally.enters == 1);
        CHECK(tally.exits == 1);
        enable<physics::box_collider>(fixture, volume, true);
        tally.run(fixture, 5);
        CHECK(tally.enters == 2);
        CHECK(tally.exits == 1);
    }

    TEST_CASE("switched off - what sleeps on a collider that is switched off wakes and falls") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        ecs::entity shelf = {};
        SUBCASE("beside a rigid_body") {
            shelf = fixture.spawn_box(
              math::vec3(0.0f, 3.0f, 0.0f),
              physics::motion_type::STATIC,
              math::vec3(1.0f, 0.1f, 1.0f)
            );
        }
        SUBCASE("on its own") {
            shelf = fixture.create_at(math::vec3(0.0f, 3.0f, 0.0f));
            physics::box_collider slab = {};
            slab.halfExtents = math::vec3(1.0f, 0.1f, 1.0f);
            CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(shelf, slab));
        }
        const ecs::entity box = fixture.spawn_box(math::vec3(0.0f, 3.6f, 0.0f));
        for (u32 step = 0; step < 600 && !fixture.settled(box); ++step) {
            fixture.run_step();
        }
        REQUIRE(fixture.settled(box));
        enable<physics::box_collider>(fixture, shelf, false);
        fixture.run_steps(30);
        CHECK(fixture.position_of(box).y < 3.0f);
    }

    TEST_CASE("switched off - a physics_material that is off leaves the standard surface") {
        // The floor has no bounce, so the ball's restitution alone decides (the larger of the two counts).
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        (void)fixture.spawn_ground();
        const ecs::entity ball = fixture.spawn_sphere(math::vec3(0.0f, 3.0f, 0.0f));
        physics::physics_material rubber = {};
        rubber.restitution = 0.9f;
        CONJURE_REQUIRE_OK(fixture.world.add<physics::physics_material>(ball, rubber));
        bool bounces = false;
        SUBCASE("on, it bounces") {
            fixture.run_steps(10);
            bounces = true;
        }
        SUBCASE("off before there is a body") {
            enable<physics::physics_material>(fixture, ball, false);
            fixture.run_steps(10);
        }
        SUBCASE("off while it falls") {
            fixture.run_steps(10);
            enable<physics::physics_material>(fixture, ball, false);
        }
        SUBCASE("off and on while it falls") {
            fixture.run_steps(5);
            enable<physics::physics_material>(fixture, ball, false);
            fixture.run_steps(5);
            enable<physics::physics_material>(fixture, ball, true);
            bounces = true;
        }
        REQUIRE(fixture.position_of(ball).y > 2.0f);
        f32 fastestRise = 0.0f;
        for (u32 step = 0; step < 90; ++step) {
            fixture.run_step();
            fastestRise = std::max(fastestRise, stored_velocity(fixture, ball).y);
        }
        // It lands at about 7 m/s.
        if (bounces) {
            CHECK(fastestRise > 4.0f);
        } else {
            CHECK(fastestRise < 0.5f);
        }
    }

    TEST_CASE("switched off - a character that is off is gone and walks on when it is on again") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        (void)fixture.spawn_ground();
        physics::character_controller walking = {};
        walking.velocity = math::vec3(2.0f, 0.0f, 0.0f);
        const ecs::entity walker = fixture.spawn_character(math::vec3(0.0f, 0.05f, 0.0f), walking);
        fixture.run_steps(30);
        const math::vec3 stopped = fixture.transform_position(walker);
        REQUIRE(stopped.x > 0.5f);
        REQUIRE(fixture.physics.has_body(walker));

        enable<physics::character_controller>(fixture, walker, false);
        fixture.run_steps(30);
        CHECK_FALSE(fixture.physics.has_body(walker));
        CHECK_FALSE(fixture.physics.character_ground(walker).has_value());
        CHECK(fixture.transform_position(walker) == stopped);
        CHECK_FALSE(fixture.world.has<scene::interpolated_transform>(walker));

        enable<physics::character_controller>(fixture, walker, true);
        fixture.run_steps(30);
        CHECK(fixture.physics.has_body(walker));
        CHECK(fixture.transform_position(walker).x > stopped.x + 0.5f);
        CHECK(fixture.world.has<scene::interpolated_transform>(walker));
    }

    TEST_CASE("switched off - the body beside a character that is off takes over, and gives way again") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs, weightless_settings());
        const ecs::entity actor = fixture.spawn_box(math::vec3(0.0f));
        CONJURE_REQUIRE_OK(fixture.world.add<physics::character_controller>(actor));
        fixture.run_steps(2);
        REQUIRE(fixture.physics.character_ground(actor).has_value());
        enable<physics::character_controller>(fixture, actor, false);
        fixture.run_step();
        CHECK(fixture.physics.has_body(actor));
        CHECK_FALSE(fixture.physics.character_ground(actor).has_value());
        CHECK(fixture.physics.body_count() == 1);
        CHECK(fixture.world.has<scene::interpolated_transform>(actor));
        enable<physics::character_controller>(fixture, actor, true);
        fixture.run_step();
        CHECK(fixture.physics.character_ground(actor).has_value());
        CHECK(fixture.physics.body_count() == 1);
    }

    TEST_CASE("switched off - what is switched off between the push and the pull stays where it is") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs, weightless_settings());
        const math::vec3 velocity = math::vec3(2.0f, 0.0f, 0.0f);
        const ecs::entity root = spawn_moving_box(fixture, math::vec3(0.0f), velocity);
        const ecs::entity holder = fixture.create_at(math::vec3(0.0f, 10.0f, 0.0f));
        const ecs::entity child = spawn_moving_box(fixture, math::vec3(1.0f, 0.0f, 0.0f), velocity);
        scene::parent link = {};
        link.value = holder;
        CONJURE_REQUIRE_OK(fixture.world.add<scene::parent>(child, link));
        physics::character_controller walking = {};
        walking.velocity = velocity;
        walking.flags = physics::character_flags::NONE;
        const ecs::entity walker = fixture.spawn_character(math::vec3(0.0f, 20.0f, 0.0f), walking);
        fixture.run_steps(5);
        const std::array<ecs::entity, 3> movers = {root, child, walker};
        std::array<math::vec3, 3> places = {};
        for (usize index = 0; index < movers.size(); ++index) {
            CAPTURE(index);
            places[index] = fixture.transform_position(movers[index]);
        }
        REQUIRE(places[0].x > 0.1f);
        REQUIRE(places[1].x > 1.1f);
        REQUIRE(places[2].x > 0.1f);

        fixture.physics.push_transforms(STEP);
        fixture.physics.step(STEP);
        enable<physics::rigid_body>(fixture, root, false);
        enable<physics::rigid_body>(fixture, child, false);
        enable<physics::character_controller>(fixture, walker, false);
        fixture.physics.pull_transforms();
        fixture.physics.collect_contact_events();
        for (usize index = 0; index < movers.size(); ++index) {
            CAPTURE(index);
            CHECK(fixture.transform_position(movers[index]) == places[index]);
        }
        fixture.run_steps(3);
        for (usize index = 0; index < movers.size(); ++index) {
            CAPTURE(index);
            CHECK(fixture.transform_position(movers[index]) == places[index]);
        }
        CHECK(fixture.position_of(root) == places[0]);
        CHECK(fixture.position_of(child) == places[1] + math::vec3(0.0f, 10.0f, 0.0f));
    }

    TEST_CASE("switched off - off and on before the push leaves one body that goes on") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs, weightless_settings());
        const ecs::entity box = spawn_moving_box(fixture, math::vec3(0.0f), math::vec3(2.0f, 0.0f, 0.0f));
        const ecs::entity wall = fixture.create_at(math::vec3(0.0f, 10.0f, 0.0f));
        CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(wall));
        const ecs::entity walker = fixture.spawn_character(math::vec3(0.0f, 20.0f, 0.0f));
        fixture.run_steps(5);
        REQUIRE(fixture.physics.body_count() == 3);
        const f32 before = fixture.transform_position(box).x;

        enable<physics::rigid_body>(fixture, box, false);
        enable<physics::rigid_body>(fixture, box, true);
        enable<physics::box_collider>(fixture, wall, false);
        enable<physics::box_collider>(fixture, wall, true);
        enable<physics::character_controller>(fixture, walker, false);
        enable<physics::character_controller>(fixture, walker, true);
        fixture.run_steps(30);
        CHECK(fixture.physics.body_count() == 3);
        CHECK(fixture.physics.has_body(box));
        CHECK(fixture.physics.has_body(wall));
        CHECK(fixture.physics.character_ground(walker).has_value());
        CHECK(fixture.transform_position(box).x == doctest::Approx(before + 1.0f).epsilon(0.01));
        CHECK(fixture.world.has<scene::interpolated_transform>(box));
        CHECK(fixture.world.has<scene::interpolated_transform>(walker));
    }

    TEST_CASE("switched off - what is off before the first push gets no body, nor a pose to be drawn from") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        const ecs::entity wall = fixture.create_at(math::vec3(0.0f));
        CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(wall));
        const ecs::entity box = fixture.spawn_box(math::vec3(5.0f, 0.0f, 0.0f));
        SUBCASE("switched off one after the other") {
            enable<physics::box_collider>(fixture, wall, false);
            enable<physics::rigid_body>(fixture, box, false);
            enable<physics::box_collider>(fixture, box, false);
        }
        SUBCASE("in one command buffer, where each still sees the other") {
            ecs::command_buffer commands(fixture.world);
            commands.set_component_enabled(wall, fixture.registry.id_of<physics::box_collider>(), false);
            commands.set_component_enabled(box, fixture.registry.id_of<physics::rigid_body>(), false);
            commands.set_component_enabled(box, fixture.registry.id_of<physics::box_collider>(), false);
            (void)fixture.world.flush(commands);
        }
        SUBCASE("in a world that physics is attached to afterwards") {
            fixture.physics.detach();
            enable<physics::box_collider>(fixture, wall, false);
            enable<physics::rigid_body>(fixture, box, false);
            enable<physics::box_collider>(fixture, box, false);
            CONJURE_REQUIRE_OK(fixture.physics.attach(fixture.world));
        }
        fixture.run_steps(3);
        CHECK_FALSE(fixture.physics.has_body(wall));
        CHECK_FALSE(fixture.physics.has_body(box));
        CHECK(fixture.physics.body_count() == 0);
        CHECK(fixture.physics.stats().bodiesWithoutShape == 0);
        CHECK_FALSE(fixture.world.has<scene::interpolated_transform>(box));
        CHECK(fixture.transform_position(box) == math::vec3(5.0f, 0.0f, 0.0f));
    }

    TEST_CASE("switched off - what is off changes nothing about how the others move, to the last bit") {
        const auto run = [](bool withSwitchedOff) {
            core::jobs::job_system jobs = {};
            physics_fixture fixture(jobs);
            (void)fixture.spawn_ground();
            std::vector<ecs::entity> boxes = {};
            for (u32 index = 0; index < 20; ++index) {
                const f32 row = static_cast<f32>(index / 5);
                const f32 x = static_cast<f32>(index % 5) * 0.9f + row * 0.2f;
                boxes.push_back(fixture.spawn_box(math::vec3(x, 1.0f + row * 1.1f, 0.0f)));
            }
            if (withSwitchedOff) {
                // In the middle of the heap, where any of them would be hit.
                const ecs::entity wall = fixture.create_at(math::vec3(2.0f, 1.0f, 0.0f));
                CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(wall));
                enable<physics::box_collider>(fixture, wall, false);
                const ecs::entity walker = fixture.spawn_character(math::vec3(1.0f, 0.5f, 0.0f));
                enable<physics::character_controller>(fixture, walker, false);
            }
            std::vector<math::transform> poses = {};
            for (u32 step = 0; step < 120; ++step) {
                fixture.run_step();
                for (const ecs::entity box : boxes) {
                    const std::optional<math::transform> pose = fixture.physics.body_pose(box);
                    REQUIRE(pose.has_value());
                    poses.push_back(*pose);
                }
            }
            return poses;
        };
        const std::vector<math::transform> without = run(false);
        const std::vector<math::transform> with = run(true);
        REQUIRE(without.size() == with.size());
        usize different = 0;
        for (usize index = 0; index < without.size(); ++index) {
            if (std::memcmp(&without[index], &with[index], sizeof(math::transform)) != 0) {
                ++different;
            }
        }
        CHECK(different == 0);
    }

    TEST_CASE("switched off - the same switches give the same run to the last bit, with workers too [parallel]") {
        // A body that is made again gets a new place among the bodies, which must be the same one in every run.
        const auto run = [](core::jobs::job_system &jobs) {
            physics_fixture fixture(jobs);
            (void)fixture.spawn_ground();
            std::vector<ecs::entity> boxes = {};
            for (u32 index = 0; index < 40; ++index) {
                const f32 row = static_cast<f32>(index / 8);
                const f32 x = static_cast<f32>(index % 8) * 1.05f + row * 0.3f;
                boxes.push_back(fixture.spawn_box(math::vec3(x, 1.0f + row * 1.1f, 0.0f)));
            }
            std::vector<step_record> records = {};
            for (u32 step = 0; step < 180; ++step) {
                if (step % 10 == 5) {
                    // In every round some boxes stop or go on, some lose or get their collider, and some entities
                    // are off or on, several in one push.
                    const u32 round = step / 10;
                    const bool enabled = round % 2 == 1;
                    for (u32 index = round / 2 % 5; index < boxes.size(); index += 5) {
                        if (index % 3 == 0) {
                            enable<physics::rigid_body>(fixture, boxes[index], enabled);
                        } else if (index % 3 == 1) {
                            enable<physics::box_collider>(fixture, boxes[index], enabled);
                        } else if (enabled) {
                            CONJURE_REQUIRE_OK(fixture.world.remove<scene::disabled>(boxes[index]));
                        } else {
                            CONJURE_REQUIRE_OK(fixture.world.add<scene::disabled>(boxes[index]));
                        }
                    }
                }
                fixture.run_step();
                step_record record = {};
                for (const ecs::entity box : boxes) {
                    const scene::local_transform *local = fixture.world.get<scene::local_transform>(box);
                    REQUIRE(local != nullptr);
                    record.poses.push_back(local->to_transform());
                }
                const std::span<const physics::contact_event> events = fixture.physics.contact_events();
                record.events.assign(events.begin(), events.end());
                records.push_back(std::move(record));
            }
            return records;
        };
        core::jobs::job_system inlineJobs = {};
        const std::vector<step_record> first = run(inlineJobs);
        const std::vector<step_record> second = run(inlineJobs);
        core::jobs::job_system parallelJobs = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = parallel_worker_count();
        REQUIRE(parallelJobs.start(desc).has_value());
        const std::vector<step_record> parallel = run(parallelJobs);
        parallelJobs.stop();
        REQUIRE(first.size() == second.size());
        REQUIRE(first.size() == parallel.size());
        for (usize step = 0; step < first.size(); ++step) {
            CAPTURE(step);
            CHECK(first[step] == second[step]);
            CHECK(first[step] == parallel[step]);
        }
    }

    TEST_CASE("regression - #428 an entity that is off has no body, and goes on from where it is when it is on") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs, weightless_settings());
        family home(fixture);
        bool throughParent = false;
        SUBCASE("disabled itself") {
        }
        SUBCASE("under a disabled parent") {
            throughParent = true;
        }
        add_moving_box(fixture, home.member, math::vec3(2.0f, 0.0f, 0.0f));
        fixture.run_steps(30);
        const math::vec3 stopped = fixture.transform_position(home.member);
        REQUIRE(stopped.x > 0.9f);
        REQUIRE(hit_from_above(fixture, stopped.x) == home.member);

        home.enable_entity(throughParent, false);
        CHECK(hit_from_above(fixture, stopped.x).is_null());
        fixture.run_steps(30);
        CHECK_FALSE(fixture.physics.has_body(home.member));
        CHECK(fixture.physics.body_count() == 0);
        CHECK(fixture.physics.stats().bodiesWithoutShape == 0);
        CHECK(fixture.transform_position(home.member) == stopped);
        CHECK_FALSE(fixture.world.has<scene::interpolated_transform>(home.member));
        CHECK(stored_velocity(fixture, home.member).x == doctest::Approx(2.0f));

        // Moved while it is off, it is drawn at the new place from the first frame on.
        home.stage.move_to(home.member, math::vec3(20.0f, 0.0f, 0.0f));
        fixture.run_step();
        home.enable_entity(throughParent, true);
        CHECK(home.stage.draw(home.member).x == doctest::Approx(20.0f));
        fixture.run_step();
        CHECK(fixture.physics.has_body(home.member));
        CHECK(home.stage.draw(home.member).x == doctest::Approx(20.0f).epsilon(0.01));
        fixture.run_steps(29);
        CHECK(fixture.transform_position(home.member).x == doctest::Approx(21.0f).epsilon(0.01));
        CHECK(fixture.physics.body_count() == 1);
        CHECK(fixture.world.has<scene::interpolated_transform>(home.member));
    }

    TEST_CASE("regression - #428 a trigger of an entity that is off ends with EXIT and starts with ENTER") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs, weightless_settings());
        family home(fixture);
        bool throughParent = false;
        SUBCASE("disabled itself") {
        }
        SUBCASE("under a disabled parent") {
            throughParent = true;
        }
        physics::box_collider volume = {};
        volume.halfExtents = math::vec3(2.0f);
        volume.isTrigger = true;
        CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(home.member, volume));
        trigger_tally tally = {};
        tally.trigger = home.member;
        tally.other = fixture.spawn_box(math::vec3(0.0f));
        tally.run(fixture, 5);
        REQUIRE(tally.enters == 1);
        home.enable_entity(throughParent, false);
        tally.run(fixture, 5);
        CHECK(tally.enters == 1);
        CHECK(tally.exits == 1);
        home.enable_entity(throughParent, true);
        tally.run(fixture, 5);
        CHECK(tally.enters == 2);
        CHECK(tally.exits == 1);
    }

    TEST_CASE("regression - #428 what sleeps on an entity that is switched off wakes and falls") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        family home(fixture);
        bool throughParent = false;
        SUBCASE("disabled itself") {
        }
        SUBCASE("under a disabled parent") {
            throughParent = true;
        }
        physics::box_collider slab = {};
        slab.halfExtents = math::vec3(1.0f, 0.1f, 1.0f);
        CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(home.member, slab));
        const ecs::entity box = fixture.spawn_box(math::vec3(0.0f, 0.6f, 0.0f));
        for (u32 step = 0; step < 600 && !fixture.settled(box); ++step) {
            fixture.run_step();
        }
        REQUIRE(fixture.settled(box));
        home.enable_entity(throughParent, false);
        fixture.run_steps(30);
        CHECK(fixture.position_of(box).y < 0.0f);
    }

    TEST_CASE("regression - #428 the character of an entity that is off is gone and walks on when it is on again") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        family home(fixture);
        bool throughParent = false;
        SUBCASE("disabled itself") {
        }
        SUBCASE("under a disabled parent") {
            throughParent = true;
        }
        (void)fixture.spawn_ground();
        physics::character_controller walking = {};
        walking.velocity = math::vec3(2.0f, 0.0f, 0.0f);
        CONJURE_REQUIRE_OK(fixture.world.add<physics::character_controller>(home.member, walking));
        fixture.run_steps(30);
        const math::vec3 stopped = fixture.transform_position(home.member);
        REQUIRE(stopped.x > 0.5f);
        home.enable_entity(throughParent, false);
        fixture.run_steps(30);
        CHECK_FALSE(fixture.physics.has_body(home.member));
        CHECK_FALSE(fixture.physics.character_ground(home.member).has_value());
        CHECK(fixture.transform_position(home.member) == stopped);
        CHECK_FALSE(fixture.world.has<scene::interpolated_transform>(home.member));
        home.enable_entity(throughParent, true);
        fixture.run_steps(30);
        CHECK(fixture.physics.has_body(home.member));
        CHECK(fixture.transform_position(home.member).x > stopped.x + 0.5f);
    }

    TEST_CASE("regression - #428 an entity disabled itself and under a disabled parent needs both to be on") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs, weightless_settings());
        family home(fixture);
        add_moving_box(fixture, home.member, math::vec3(0.0f));
        fixture.run_step();
        REQUIRE(fixture.physics.has_body(home.member));
        bool parentFirst = false;
        SUBCASE("the parent is on first") {
            parentFirst = true;
        }
        SUBCASE("the entity is on first") {
        }
        home.enable_entity(false, false);
        home.enable_entity(true, false);
        fixture.run_step();
        home.enable_entity(parentFirst, true);
        fixture.run_step();
        CHECK_FALSE(fixture.physics.has_body(home.member));
        CHECK(fixture.physics.body_count() == 0);
        home.enable_entity(!parentFirst, true);
        fixture.run_step();
        CHECK(fixture.physics.has_body(home.member));
        CHECK(fixture.physics.body_count() == 1);
    }

    TEST_CASE("regression - #428 both tags may leave an entity in one command buffer") {
        // Each observer still sees the other tag, so neither may take it for a reason to do nothing.
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        const ecs::entity wall = fixture.create_at(math::vec3(0.0f));
        CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(wall));
        CONJURE_REQUIRE_OK(fixture.world.add<scene::disabled>(wall));
        CONJURE_REQUIRE_OK(fixture.world.add<scene::inactive>(wall));
        fixture.run_step();
        REQUIRE_FALSE(fixture.physics.has_body(wall));
        ecs::command_buffer commands(fixture.world);
        commands.remove<scene::disabled>(wall);
        commands.remove<scene::inactive>(wall);
        (void)fixture.world.flush(commands);
        fixture.run_step();
        CHECK(fixture.physics.has_body(wall));
    }

    TEST_CASE("regression - #428 components that change while the entity is off count when it is on") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        family home(fixture);
        add_moving_box(fixture, home.member, math::vec3(0.0f));
        fixture.run_step();
        const math::vec3 stopped = fixture.transform_position(home.member);
        home.enable_entity(false, false);
        // Switched, added and removed: no body meanwhile.
        enable<physics::rigid_body>(fixture, home.member, false);
        fixture.run_step();
        CHECK(fixture.physics.body_count() == 0);
        enable<physics::box_collider>(fixture, home.member, false);
        enable<physics::box_collider>(fixture, home.member, true);
        physics::sphere_collider ball = {};
        ball.offset = math::vec3(5.0f, 0.0f, 0.0f);
        CONJURE_REQUIRE_OK(fixture.world.add<physics::sphere_collider>(home.member, ball));
        CONJURE_REQUIRE_OK(fixture.world.remove<physics::box_collider>(home.member));
        fixture.run_step();
        CHECK(fixture.physics.body_count() == 0);
        CHECK(fixture.physics.stats().bodiesWithoutShape == 0);

        home.enable_entity(false, true);
        fixture.run_steps(10);
        // The sphere alone, standing still: the rigid_body is still off.
        CHECK(hit_from_above(fixture, 5.0f) == home.member);
        CHECK(hit_from_above(fixture, 0.0f).is_null());
        CHECK(fixture.transform_position(home.member) == stopped);
    }

    TEST_CASE("regression - #428 an entity that is off and on before the push has one body that goes on") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs, weightless_settings());
        family home(fixture);
        bool throughParent = false;
        SUBCASE("disabled itself") {
        }
        SUBCASE("under a disabled parent") {
            throughParent = true;
        }
        add_moving_box(fixture, home.member, math::vec3(2.0f, 0.0f, 0.0f));
        fixture.run_steps(5);
        const f32 before = fixture.transform_position(home.member).x;
        home.enable_entity(throughParent, false);
        home.enable_entity(throughParent, true);
        fixture.run_steps(30);
        CHECK(fixture.physics.body_count() == 1);
        CHECK(fixture.transform_position(home.member).x == doctest::Approx(before + 1.0f).epsilon(0.01));
        CHECK(fixture.world.has<scene::interpolated_transform>(home.member));
    }

    TEST_CASE("regression - #428 an entity that is off before the first push gets no body") {
        bool throughParent = false;
        bool attachLater = false;
        SUBCASE("disabled itself") {
        }
        SUBCASE("under a disabled parent") {
            throughParent = true;
        }
        SUBCASE("disabled itself, in a world that physics is attached to afterwards") {
            attachLater = true;
        }
        SUBCASE("under a disabled parent, in a world that physics is attached to afterwards") {
            throughParent = true;
            attachLater = true;
        }
        // A loop, not a second row of subcases: doctest enters one subcase of a level in each run.
        for (const bool componentsFirst : {true, false}) {
            CAPTURE(componentsFirst);
            core::jobs::job_system jobs = {};
            physics_fixture fixture(jobs);
            family home(fixture);
            if (attachLater) {
                fixture.physics.detach();
            }
            if (componentsFirst) {
                add_moving_box(fixture, home.member, math::vec3(0.0f));
            }
            home.enable_entity(throughParent, false);
            if (!componentsFirst) {
                add_moving_box(fixture, home.member, math::vec3(0.0f));
            }
            if (attachLater) {
                CONJURE_REQUIRE_OK(fixture.physics.attach(fixture.world));
            }
            fixture.run_steps(3);
            CHECK(fixture.physics.body_count() == 0);
            CHECK(fixture.physics.stats().bodiesWithoutShape == 0);
            CHECK_FALSE(fixture.world.has<scene::interpolated_transform>(home.member));
            CHECK(fixture.transform_position(home.member) == math::vec3(0.0f));
            home.enable_entity(throughParent, true);
            fixture.run_step();
            CHECK(fixture.physics.has_body(home.member));
        }
    }

    TEST_CASE("regression - #428 a child whose tag has not come yet gets no body under a disabled parent") {
        // The parent component alone, as a prefab's children have it between a query scope and the link pass.
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        const ecs::entity holder = fixture.create_at(math::vec3(0.0f));
        const ecs::entity middle = fixture.create_at(math::vec3(0.0f));
        const ecs::entity member = fixture.spawn_box(math::vec3(0.0f));
        scene::parent link = {};
        link.value = holder;
        CONJURE_REQUIRE_OK(fixture.world.add<scene::parent>(middle, link));
        link.value = middle;
        CONJURE_REQUIRE_OK(fixture.world.add<scene::parent>(member, link));
        CONJURE_REQUIRE_OK(fixture.world.add<scene::disabled>(holder));
        fixture.run_steps(3);
        CHECK(fixture.physics.body_count() == 0);
        CHECK(fixture.transform_position(member) == math::vec3(0.0f));
        CHECK_FALSE(fixture.world.has<scene::interpolated_transform>(member));
        SUBCASE("the parent is enabled before the tag comes") {
        }
        SUBCASE("the tag comes and goes") {
            CONJURE_REQUIRE_OK(fixture.world.add<scene::inactive>(member));
            fixture.run_steps(3);
            CHECK(fixture.physics.body_count() == 0);
            CONJURE_REQUIRE_OK(fixture.world.remove<scene::inactive>(member));
        }
        CONJURE_REQUIRE_OK(fixture.world.remove<scene::disabled>(holder));
        fixture.run_step();
        CHECK(fixture.physics.has_body(member));
    }

    TEST_CASE("regression - #428 entities switched off between the push and the pull stay where they are") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs, weightless_settings());
        family home(fixture);
        const math::vec3 velocity = math::vec3(2.0f, 0.0f, 0.0f);
        const ecs::entity root = home.stage.create_at(math::vec3(0.0f, 10.0f, 0.0f));
        const ecs::entity walker = home.stage.create_at(math::vec3(0.0f, 20.0f, 0.0f));
        add_moving_box(fixture, home.member, velocity);
        add_moving_box(fixture, root, velocity);
        physics::character_controller walking = {};
        walking.velocity = velocity;
        walking.flags = physics::character_flags::NONE;
        CONJURE_REQUIRE_OK(fixture.world.add<physics::character_controller>(walker, walking));
        fixture.run_steps(5);
        const std::array<ecs::entity, 3> movers = {home.member, root, walker};
        std::array<math::vec3, 3> places = {};
        for (usize index = 0; index < movers.size(); ++index) {
            CAPTURE(index);
            places[index] = fixture.transform_position(movers[index]);
            REQUIRE(places[index].x > 0.1f);
        }
        fixture.physics.push_transforms(STEP);
        fixture.physics.step(STEP);
        CONJURE_REQUIRE_OK(home.stage.scene.set_enabled(home.holder, false));
        CONJURE_REQUIRE_OK(home.stage.scene.set_enabled(root, false));
        CONJURE_REQUIRE_OK(home.stage.scene.set_enabled(walker, false));
        fixture.physics.pull_transforms();
        fixture.physics.collect_contact_events();
        fixture.run_steps(3);
        for (usize index = 0; index < movers.size(); ++index) {
            CAPTURE(index);
            CHECK(fixture.transform_position(movers[index]) == places[index]);
        }
        CHECK(fixture.physics.body_count() == 0);
    }
}
