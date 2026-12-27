#include "conjure/testing/doctest.h"

#include "physics_test_fixture.h"

#include "conjure/core/jobs/job_system.h"
#include "conjure/core/math.h"
#include "conjure/physics/components.h"
#include "conjure/scene/components.h"

#include <cmath>

using namespace conjure;
using namespace physics_test;

namespace {
    // A sideways change here can only have come from the platform assist.
    [[nodiscard]] ecs::entity slippery_box(
      physics_fixture &fixture,
      const math::vec3 &at,
      const math::vec3 &half = math::vec3(0.5f)
    ) {
        const auto load = fixture.spawn_box(at, physics::motion_type::DYNAMIC, half);
        physics::physics_material ice = {};
        ice.friction = 0.0f;
        CONJURE_REQUIRE_OK(fixture.world.add<physics::physics_material>(load, ice));
        auto &body = CONJURE_REQUIRE_NOT_NULL(fixture.world.get<physics::rigid_body>(load));
        body.linearDamping = 0.0f;
        body.angularDamping = 0.0f;
        return load;
    }

    [[nodiscard]] math::vec3 speed_of(const physics_fixture &fixture, ecs::entity load) {
        return CONJURE_REQUIRE_NOT_NULL(fixture.world.get<physics::rigid_body>(load)).linearVelocity;
    }

    [[nodiscard]] ecs::entity deck(physics_fixture &fixture, f32 x = 0.0f, f32 width = 6.0f) {
        return fixture.spawn_box(
          math::vec3(x, -0.5f, 0.0f), physics::motion_type::KINEMATIC, math::vec3(width * 0.5f, 0.5f, 3.0f)
        );
    }

    void move_deck(physics_fixture &fixture, ecs::entity platform, const math::vec3 &velocity) {
        CONJURE_REQUIRE_OK(fixture.physics.set_linear_velocity(platform, velocity));
        fixture.run_step();
    }
}

TEST_SUITE("physics/moving_platform") {

    TEST_CASE("moving_platform - a load straddling two child plates takes the owner's motion once") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto cart = f.create_at(math::vec3(0.0f, -0.5f, 0.0f));
        physics::rigid_body driven = {};
        driven.motionType = physics::motion_type::KINEMATIC;
        CONJURE_REQUIRE_OK(f.world.add<physics::rigid_body>(cart, driven));
        CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(cart));
        for (const f32 x : {-1.0f, 1.0f}) {
            const auto plate = f.create_at(math::vec3(x, 0.0f, 0.0f));
            CONJURE_REQUIRE_OK(f.world.add<scene::parent>(plate, scene::parent{cart}));
            physics::box_collider deckPart = {};
            deckPart.halfExtents = math::vec3(1.0f, 0.5f, 2.0f);
            CONJURE_REQUIRE_OK(f.world.add<physics::box_collider>(plate, deckPart));
        }
        const auto load = slippery_box(f, math::vec3(0.0f, 0.497f, 0.0f));
        f.run_steps(10);
        REQUIRE(f.physics.has_body(cart));
        move_deck(f, cart, math::vec3(2.0f, 0.0f, 0.0f));
        CHECK(std::abs(speed_of(f, load).x - 2.0f) < 0.001f);
    }

    TEST_CASE("moving_platform - replacing the only plate keeps the rider's previous motion") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto lift = f.create_at(math::vec3(0.0f, -0.5f, 0.0f));
        physics::rigid_body driven = {};
        driven.motionType = physics::motion_type::KINEMATIC;
        CONJURE_REQUIRE_OK(f.world.add<physics::rigid_body>(lift, driven));
        CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(lift));
        const auto plate = f.create_at(math::vec3(0.0f));
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(plate, scene::parent{lift}));
        physics::box_collider surface = {};
        surface.halfExtents = math::vec3(3.0f, 0.5f, 3.0f);
        CONJURE_REQUIRE_OK(f.world.add<physics::box_collider>(plate, surface));
        const auto load = slippery_box(f, math::vec3(1.5f, 0.497f, 0.0f));
        f.run_steps(10);

        bool keepMoving = false;
        bool turn = false;
        SUBCASE("move again at the same speed") {
            keepMoving = true;
        }
        SUBCASE("stop after a sideways move") {}
        SUBCASE("stop turning with the new plate off centre") {
            turn = true;
        }
        math::transform target = {};
        target.position = f.position_of(lift);
        if (turn) {
            target.rotation = glm::angleAxis(2.0f * STEP, math::vec3(0.0f, 1.0f, 0.0f));
        } else {
            target.position.x += 2.0f * STEP;
        }
        CONJURE_REQUIRE_OK(f.physics.move_kinematic(lift, target));
        f.run_step();
        const auto first = speed_of(f, load);
        REQUIRE(std::abs(first.x - (turn ? 0.0f : 2.0f)) < 0.01f);
        REQUIRE(std::abs(first.z - (turn ? -3.0f : 0.0f)) < 0.01f);

        CONJURE_REQUIRE_OK(f.world.remove<physics::box_collider>(plate));
        REQUIRE_FALSE(f.physics.has_body(lift));
        surface.offset.x = turn ? 1.0f : 0.0f;
        CONJURE_REQUIRE_OK(f.world.add<physics::box_collider>(plate, surface));
        if (keepMoving) {
            target.position.x += 2.0f * STEP;
            CONJURE_REQUIRE_OK(f.physics.move_kinematic(lift, target));
        }
        f.run_step();
        const auto second = speed_of(f, load);
        CHECK(std::abs(second.x - (keepMoving ? 2.0f : 0.0f)) < 0.01f);
        CHECK(std::abs(second.z) < 0.01f);
    }

    TEST_CASE("moving_platform - an animated door keeps the load riding through shape changes") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto ferry = deck(f);
        CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(ferry));
        const auto door = f.create_at(math::vec3(5.0f, 0.0f, 0.0f));
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(door, scene::parent{ferry}));
        physics::box_collider panel = {};
        panel.halfExtents = math::vec3(1.0f);
        CONJURE_REQUIRE_OK(f.world.add<physics::box_collider>(door, panel));
        const auto load = slippery_box(f, math::vec3(0.0f, 0.497f, 0.0f));
        f.run_steps(10);
        SUBCASE("the door turns while the ferry changes speed") {
            for (const f32 speed : {2.0f, 4.0f, -2.0f, 0.0f}) {
                auto &pose = CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::local_transform>(door));
                pose.rotation = glm::angleAxis(0.25f, math::vec3(0.0f, 1.0f, 0.0f)) * pose.rotation;
                move_deck(f, ferry, math::vec3(speed, 0.0f, 0.0f));
                CHECK(std::abs(speed_of(f, load).x - speed) < 0.001f);
            }
        }
        SUBCASE("moving the door shifts the turning centre across the load") {
            CONJURE_REQUIRE_OK(f.physics.set_angular_velocity(ferry, math::vec3(0.0f, 1.0f, 0.0f)));
            f.run_step();
            REQUIRE(speed_of(f, load).z > 0.5f);
            f.world.get<scene::local_transform>(door)->position.x = -5.0f;
            f.run_step();
            CHECK(speed_of(f, load).z < -0.5f);
        }
    }

    TEST_CASE("moving_platform - a flat centred load does not yaw an unlocked cart") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto cart = slippery_box(f, math::vec3(0.0f, -0.5f, 0.0f), math::vec3(3.0f, 0.5f, 3.0f));
        CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(cart));
        const auto crate = slippery_box(f, math::vec3(0.0f, 0.497f, 0.0f));
        CONJURE_REQUIRE_OK(f.physics.add_impulse(cart, math::vec3(4.0f, 0.0f, 1.0f)));
        f.run_step();
        REQUIRE(speed_of(f, crate).x > 0.1f);
        const auto &body = CONJURE_REQUIRE_NOT_NULL(f.world.get<const physics::rigid_body>(cart));
        CHECK(std::abs(body.angularVelocity.y) < 0.001f);
    }

    TEST_CASE("moving_platform - a box turns at the tangent of its centre") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto table = deck(f);
        CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(table));
        const auto crate = slippery_box(f, math::vec3(1.5f, 0.497f, 0.25f));
        CONJURE_REQUIRE_OK(f.physics.set_angular_velocity(table, math::vec3(0.0f, 2.0f, 0.0f)));
        f.run_step();
        CHECK(std::abs(speed_of(f, crate).x - 0.5f) < 0.001f);
        CHECK(std::abs(speed_of(f, crate).z + 3.0f) < 0.001f);
    }

    TEST_CASE("moving_platform - a ferry carries a cart and its freight once in either id order") {
        for (const bool ferryFirst : {true, false}) {
            CAPTURE(ferryFirst);
            core::jobs::job_system jobs = {};
            physics_fixture f(jobs);
            ecs::entity ferry = ferryFirst ? deck(f) : ecs::NULL_ENTITY;
            const auto cart = slippery_box(f, math::vec3(0.0f, 0.5f, 0.0f), math::vec3(2.0f, 0.5f, 2.0f));
            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(cart)).flags |=
              physics::rigid_body_flags::LOCK_ROTATION;
            CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(cart));
            if (!ferryFirst) {
                ferry = deck(f);
            }
            REQUIRE((ferry.to_u64() < cart.to_u64()) == ferryFirst);
            CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(ferry));
            const auto crate = slippery_box(f, math::vec3(0.0f, 1.5f, 0.0f));
            f.run_steps(30);
            move_deck(f, ferry, math::vec3(3.0f, 0.0f, 0.0f));
            CHECK(std::abs(speed_of(f, cart).x - 3.0f) < 0.001f);
            CHECK(std::abs(speed_of(f, crate).x - 3.0f) < 0.001f);
            // A real impulse on the cart still belongs to the cart and its crate.
            CONJURE_REQUIRE_OK(f.physics.add_impulse(cart, math::vec3(2.0f, 0.0f, 0.0f)));
            move_deck(f, ferry, math::vec3(-1.0f, 0.0f, 0.0f));
            CHECK(std::abs(speed_of(f, cart).x) < 0.001f);
            CHECK(std::abs(speed_of(f, crate).x) < 0.001f);
        }
    }

    TEST_CASE("moving_platform - friction brakes a sliding crate over the same distance on a free cart") {
        core::jobs::job_system jobs = {};
        const auto distance = [&](bool assist) {
            physics_fixture f(jobs);
            const auto cart = f.spawn_box(
              math::vec3(0.0f, -0.5f, 0.0f), physics::motion_type::DYNAMIC, math::vec3(6.0f, 0.5f, 2.0f)
            );
            auto &base = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(cart));
            base.flags = physics::rigid_body_flags::LOCK_ROTATION | physics::rigid_body_flags::LOCK_TRANSLATION_Y;
            base.linearDamping = 0.0f;
            if (assist) {
                CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(cart));
            }
            const auto crate = f.spawn_box(math::vec3(0.0f, 0.5f, 0.0f));
            auto &load = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(crate));
            load.mass = 4.0f;
            load.linearDamping = 0.0f;
            load.flags = physics::rigid_body_flags::LOCK_ROTATION;
            f.run_steps(10);
            CONJURE_REQUIRE_OK(f.physics.add_impulse(crate, math::vec3(16.0f, 0.0f, 0.0f)));
            f.run_steps(60);
            CHECK(std::abs(speed_of(f, crate).x - speed_of(f, cart).x) < 0.01f);
            return f.position_of(crate).x - f.position_of(cart).x;
        };
        const f32 plain = distance(false);
        REQUIRE(plain > 0.1f);
        CHECK(std::abs(distance(true) - plain) < 0.03f * plain);
    }

    TEST_CASE("moving_platform - a cart carries through braking but does not recapture a shot crate") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto cart = slippery_box(f, math::vec3(0.0f, -0.5f, 0.0f), math::vec3(2.0f, 0.5f, 2.0f));
        CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(cart)).flags =
          physics::rigid_body_flags::LOCK_ROTATION | physics::rigid_body_flags::LOCK_TRANSLATION_Y;
        CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(cart));
        const auto crate = slippery_box(f, math::vec3(0.0f, 0.5f, 0.0f));
        f.run_steps(10);
        for (const f32 kick : {6.0f, -6.0f}) {
            CONJURE_REQUIRE_OK(f.physics.add_impulse(cart, math::vec3(kick, 0.0f, 0.0f)));
            f.run_step();
            const f32 speed = kick > 0.0f ? 3.0f : 0.0f;
            CHECK(std::abs(speed_of(f, crate).x - speed) < 0.001f);
            CHECK(std::abs(speed_of(f, cart).x - speed) < 0.001f);
        }
        // Even a simultaneous nudge in the same direction cannot accelerate a faster departing load.
        CONJURE_REQUIRE_OK(f.physics.add_impulse(crate, math::vec3(10.0f, 0.0f, 0.0f)));
        CONJURE_REQUIRE_OK(f.physics.add_impulse(cart, math::vec3(2.0f, 0.0f, 0.0f)));
        f.run_steps(30);
        CHECK(std::abs(speed_of(f, crate).x - 10.0f) < 0.001f);
        CHECK(f.position_of(crate).x - f.position_of(cart).x > 3.5f);
        CHECK(speed_of(f, crate).y < 0.0f);
    }

    TEST_CASE("moving_platform - an already moving deck gives no extra speed on creation") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto platform = deck(f);
        const auto crate = slippery_box(f, math::vec3(0.0f, 0.497f, 0.0f));
        CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(platform));
        for (const auto body : {platform, crate}) {
            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(body)).linearVelocity.x = 5.0f;
        }
        f.run_step();
        CHECK(speed_of(f, crate).x == doctest::Approx(5.0f));
        move_deck(f, platform, math::vec3(0.0f));
        CHECK(std::abs(speed_of(f, crate).x) < 0.001f);
    }

    TEST_CASE("moving_platform - a transform jump kicks neither the old nor the new rider") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto platform = f.spawn_following_plate(math::vec3(0.0f, -0.5f, 0.0f), math::vec3(1.0f, 0.5f, 1.0f));
        CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(platform));
        const auto old = slippery_box(f, math::vec3(0.0f, 0.5f, 0.0f));
        f.run_steps(10);
        const auto next = slippery_box(f, math::vec3(6.0f, 0.5f, 0.0f));
        CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::local_transform>(platform)).position.x = 6.0f;
        f.run_step();
        CHECK(std::abs(speed_of(f, old).x) < 0.001f);
        CHECK(std::abs(f.position_of(platform).x - 6.0f) < 0.001f);
        f.run_step();
        CHECK(std::abs(speed_of(f, next).x) < 0.001f);
        CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::local_transform>(platform)).position.x += STEP;
        f.run_step();
        CHECK(std::abs(speed_of(f, next).x - 1.0f) < 0.001f);
    }

    TEST_CASE("moving_platform - sleeping a moving cart does not brake its free load") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto cart = slippery_box(f, math::vec3(0.0f, -0.5f, 0.0f), math::vec3(2.0f, 0.5f, 2.0f));
        CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(cart)).flags |=
          physics::rigid_body_flags::LOCK_ROTATION | physics::rigid_body_flags::LOCK_TRANSLATION_Y;
        CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(cart));
        const auto crate = slippery_box(f, math::vec3(0.0f, 0.5f, 0.0f));
        for (const auto body : {cart, crate}) {
            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(body)).linearVelocity.x = 2.0f;
        }
        f.run_steps(5);
        CONJURE_REQUIRE_OK(f.physics.sleep(cart));
        f.run_step();
        // The contact may wake it again in the solver. The stop itself supplies no impulse.
        CHECK(std::abs(speed_of(f, cart).x) < 0.001f);
        CHECK(std::abs(speed_of(f, crate).x - 2.0f) < 0.001f);
    }

    TEST_CASE("moving_platform - a slowly coasting cart and load sleep and stay asleep") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto cart = slippery_box(f, math::vec3(0.0f, -0.5f, 0.0f), math::vec3(2.0f, 0.5f, 2.0f));
        auto &base = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(cart));
        base.flags |= physics::rigid_body_flags::LOCK_ROTATION | physics::rigid_body_flags::LOCK_TRANSLATION_Y;
        base.linearVelocity.x = 0.012f;
        base.linearDamping = 1.0f;
        CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(cart));
        const auto crate = slippery_box(f, math::vec3(0.0f, 0.5f, 0.0f));
        CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(crate)).linearVelocity.x = 0.012f;
        f.run_steps(90);
        REQUIRE(f.settled(cart));
        REQUIRE(f.settled(crate));
        for (u32 tick = 0; tick < 120; ++tick) {
            f.run_step();
            CHECK(f.settled(cart));
            CHECK(f.settled(crate));
        }
    }

    TEST_CASE("moving_platform - a sleeping three-box stack starts, reverses, and stops together") {
        for_each_job_mode([](core::jobs::job_system &jobs) {
            physics_fixture f(jobs);
            const auto platform = deck(f);
            CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(platform));
            const auto bottom = slippery_box(f, math::vec3(0.0f, 0.5f, 0.0f));
            const auto middle = slippery_box(f, math::vec3(0.0f, 1.5f, 0.0f));
            const auto top = slippery_box(f, math::vec3(0.0f, 2.5f, 0.0f));
            f.run_steps(240);
            REQUIRE(f.settled(top));
            for (const f32 speed : {3.0f, 3.0f, -2.0f, 0.0f}) {
                CAPTURE(speed);
                move_deck(f, platform, math::vec3(speed, 0.0f, 0.0f));
                for (const auto rider : {bottom, middle, top}) {
                    CHECK_FALSE(f.settled(rider));
                    CHECK(std::abs(speed_of(f, rider).x - speed) < 0.01f);
                }
            }
        });
    }

    TEST_CASE("moving_platform - the lift gives a load its rise, descent, and stop") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto platform = deck(f);
        const auto load = slippery_box(f, math::vec3(0.0f, 0.5f, 0.0f));
        CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(platform));
        f.run_steps(60);
        for (const f32 speed : {2.0f, -3.0f, 0.0f}) {
            move_deck(f, platform, math::vec3(0.0f, speed, 0.0f));
            CHECK(std::abs(speed_of(f, load).y - speed) < 0.05f);
            CHECK(std::abs(f.position_of(load).y - f.position_of(platform).y - 1.0f) < 0.015f);
        }
    }

    TEST_CASE("moving_platform - a launching load adds the lift's rise to its own impulse") {
        // A resting crate would also rise through ordinary contact resolution. This one separates.
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto platform = deck(f);
        const auto load = slippery_box(f, math::vec3(0.0f, 0.5f, 0.0f));
        CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(platform));
        f.run_steps(60);
        CONJURE_REQUIRE_OK(f.physics.add_impulse(load, math::vec3(0.0f, 4.0f, 0.0f)));
        move_deck(f, platform, math::vec3(0.0f, 2.0f, 0.0f));
        CHECK(std::abs(speed_of(f, load).y - (6.0f - GRAVITY * STEP)) < 0.01f);
        CHECK(f.position_of(load).y - f.position_of(platform).y > 1.04f);
    }

    TEST_CASE("moving_platform - attach discovers only enabled platforms in an existing world") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        f.physics.detach();
        const auto enabled = deck(f, -5.0f);
        const auto disabled = deck(f, 5.0f);
        const auto a = slippery_box(f, math::vec3(-5.0f, 0.5f, 0.0f));
        const auto b = slippery_box(f, math::vec3(5.0f, 0.5f, 0.0f));
        CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(enabled));
        CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(disabled));
        const auto id = f.registry.id_of<physics::moving_platform>();
        CONJURE_REQUIRE_OK(f.world.set_component_enabled(disabled, id, false));
        CONJURE_REQUIRE_OK(f.physics.attach(f.world));
        f.run_steps(10);
        const math::vec3 speed(2.0f, 0.0f, 0.0f);
        CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(disabled, speed));
        move_deck(f, enabled, speed);
        CHECK(speed_of(f, a).x == doctest::Approx(2.0f));
        CHECK(std::abs(speed_of(f, b).x) < 0.001f);
    }

    TEST_CASE("moving_platform - turning changes the tangent even at constant angular speed") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto platform = deck(f);
        const auto load = f.spawn_sphere(math::vec3(2.0f, 0.25f, 0.0f), 0.25f);
        physics::physics_material ice = {};
        ice.friction = 0.0f;
        CONJURE_REQUIRE_OK(f.world.add<physics::physics_material>(load, ice));
        CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(platform));
        f.run_steps(60);
        CONJURE_REQUIRE_OK(f.physics.set_angular_velocity(platform, math::vec3(0.0f, 1.0f, 0.0f)));
        f.run_step();
        CHECK(speed_of(f, load).z == doctest::Approx(-2.0f).epsilon(0.02));
        f.run_steps(29);
        CHECK(speed_of(f, load).x < -0.8f);
        CHECK(std::abs(glm::length(f.position_of(load) - math::vec3(0.0f, 0.25f, 0.0f)) - 2.0f) < 0.05f);
    }

    TEST_CASE("moving_platform - two equal supports choose the lower full entity id once") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto first = deck(f, -1.0f, 2.0f);
        const auto second = deck(f, 1.0f, 2.0f);
        const auto load = slippery_box(f, math::vec3(0.0f, 0.497f, 0.0f), math::vec3(1.0f, 0.5f, 0.5f));
        CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(second));
        CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(first));
        REQUIRE(first.to_u64() < second.to_u64());
        CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(second, math::vec3(0.0f, 0.0f, -3.0f)));
        move_deck(f, first, math::vec3(0.0f, 0.0f, 2.0f));
        CHECK(speed_of(f, load).z == doctest::Approx(2.0f));
    }

    TEST_CASE("moving_platform - a heavy load slows its cart and preserves their total momentum") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto cart = slippery_box(f, math::vec3(0.0f, -0.5f, 0.0f), math::vec3(3.0f, 0.5f, 3.0f));
        auto &body = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(cart));
        body.flags |= physics::rigid_body_flags::LOCK_ROTATION;
        body.mass = 2.0f;
        CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(cart));
        const auto crate = slippery_box(f, math::vec3(0.0f, 0.497f, 0.0f));
        CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(crate)).mass = 4.0f;
        f.run_step();
        CONJURE_REQUIRE_OK(f.physics.add_impulse(cart, math::vec3(12.0f, 0.0f, 0.0f)));
        for (int i = 0; i < 5; ++i) {
            f.run_step();
            const f32 a = speed_of(f, cart).x;
            const f32 b = speed_of(f, crate).x;
            CHECK(std::abs(2.0f * a + 4.0f * b - 12.0f) < 0.001f);
            CHECK(std::abs(a - 2.0f) < 0.001f);
            CHECK(std::abs(b - a) < 0.001f);
        }
    }

    TEST_CASE("moving_platform - a spinning cart shares the load reaction with its axle") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto cart = slippery_box(f, math::vec3(0.0f, -0.5f, 0.0f), math::vec3(3.0f, 0.5f, 3.0f));
        CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(cart));
        const auto left = slippery_box(f, math::vec3(-2.0f, 0.497f, 0.0f));
        const auto right = slippery_box(f, math::vec3(2.0f, 0.497f, 0.0f));
        f.run_step();
        CONJURE_REQUIRE_OK(f.physics.set_angular_velocity(cart, math::vec3(0.0f, 2.0f, 0.0f)));
        f.run_step();
        const auto &body = CONJURE_REQUIRE_NOT_NULL(f.world.get<const physics::rigid_body>(cart));
        CHECK(body.angularVelocity.y > 0.0f);
        CHECK(body.angularVelocity.y < 1.9f);
        CHECK(speed_of(f, left).z > 0.5f);
        CHECK(std::abs(speed_of(f, left).z + speed_of(f, right).z + body.linearVelocity.z) < 0.001f);
    }

    TEST_CASE("moving_platform - a shot box keeps its own speed and leaves the deck") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto platform = deck(f);
        const auto load = slippery_box(f, math::vec3(0.0f, 0.5f, 0.0f));
        CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(platform));
        f.run_steps(10);
        move_deck(f, platform, math::vec3(2.0f, 0.0f, 0.0f));
        CONJURE_REQUIRE_OK(f.physics.add_impulse(load, math::vec3(12.0f, 0.0f, 0.0f)));
        f.run_steps(24);
        REQUIRE(f.position_of(load).x - f.position_of(platform).x > 4.0f);
        move_deck(f, platform, math::vec3(-2.0f, 0.0f, 0.0f));
        CHECK(speed_of(f, load).x == doctest::Approx(14.0f).epsilon(0.001));
        CHECK(speed_of(f, load).y < 0.0f);
    }

    TEST_CASE("moving_platform - no assistance without an enabled platform or a supporting surface") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto platform = deck(f);
        math::vec3 start(0.0f, 0.497f, 0.0f);
        SUBCASE("absent") {}
        SUBCASE("off") {
            CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(platform));
            const auto id = f.registry.id_of<physics::moving_platform>();
            REQUIRE(f.registry.info(id).is_switchable());
            CONJURE_REQUIRE_OK(f.world.set_component_enabled(platform, id, false));
        }
        SUBCASE("a side contact") {
            CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(platform));
            start = math::vec3(3.497f, -0.5f, 0.0f);
        }
        SUBCASE("trigger") {
            CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(platform));
            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(platform)).isTrigger = true;
        }
        SUBCASE("above but separated") {
            CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(platform));
            start.y = 0.55f;
        }
        const auto load = slippery_box(f, start);
        move_deck(f, platform, math::vec3(0.0f, 0.0f, 3.0f));
        CHECK(std::abs(speed_of(f, load).z) < 0.001f);
    }

    TEST_CASE("moving_platform - a trigger and a body jointed to the deck are no loads") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto platform = deck(f);
        CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(platform));
        const auto box = slippery_box(f, math::vec3(0.0f, 0.497f, 0.0f));
        SUBCASE("a trigger with a body of its own") {
            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(box)).isTrigger = true;
            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(box)).gravityFactor = 0.0f;
            move_deck(f, platform, math::vec3(0.0f, 0.0f, 3.0f));
            CHECK(std::abs(speed_of(f, box).z) < 0.001f);
        }
        SUBCASE("a hinge that keeps the two from colliding") {
            physics::joint hinge = {};
            hinge.other = platform;
            hinge.toWorld = false;
            hinge.anchor = math::vec3(1.0f, 0.0f, 0.0f);
            REQUIRE_FALSE(hinge.collideConnected);
            CONJURE_REQUIRE_OK(f.world.add<physics::joint>(box, hinge));
            f.run_step();
            move_deck(f, platform, math::vec3(0.0f, 0.0f, 3.0f));
            // The pin drags the box along by one side. A carried box would come without turning.
            const auto &body = CONJURE_REQUIRE_NOT_NULL(f.world.get<const physics::rigid_body>(box));
            CHECK(std::abs(body.angularVelocity.y) > 0.5f);
        }
    }

    TEST_CASE("moving_platform - a fixed or a scripted block that touches a cart's top is no load") {
        for (const auto motion : {physics::motion_type::STATIC, physics::motion_type::KINEMATIC}) {
            CAPTURE(static_cast<int>(motion));
            core::jobs::job_system jobs = {};
            physics_fixture f(jobs);
            const auto cart = slippery_box(f, math::vec3(0.0f, -0.5f, 0.0f), math::vec3(3.0f, 0.5f, 3.0f));
            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(cart)).flags |=
              physics::rigid_body_flags::LOCK_ROTATION | physics::rigid_body_flags::LOCK_TRANSLATION_Y;
            CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(cart));
            const auto block = f.spawn_box(math::vec3(-2.0f, 0.497f, 0.0f), motion);
            const auto crate = slippery_box(f, math::vec3(1.0f, 0.497f, 0.0f));
            f.run_step();
            CONJURE_REQUIRE_OK(f.physics.add_impulse(cart, math::vec3(4.0f, 0.0f, 0.0f)));
            f.run_step();
            // Cart and crate share the push. The block takes none of it.
            CHECK(std::abs(speed_of(f, cart).x - 2.0f) < 0.001f);
            CHECK(std::abs(speed_of(f, crate).x - 2.0f) < 0.001f);
            CHECK(f.position_of(block).x == doctest::Approx(-2.0f));
        }
    }

    TEST_CASE("moving_platform - a cart that gravity lifts is not its own load") {
        for (const f32 gravity : {1.0f, -1.0f}) {
            CAPTURE(gravity);
            core::jobs::job_system jobs = {};
            physics_fixture f(jobs);
            const auto cart = slippery_box(f, math::vec3(0.0f, -0.5f, 0.0f), math::vec3(3.0f, 0.5f, 3.0f));
            auto &body = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(cart));
            body.flags |= physics::rigid_body_flags::LOCK_ROTATION | physics::rigid_body_flags::LOCK_TRANSLATION_Y;
            body.gravityFactor = gravity;
            CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(cart));
            const auto crate = slippery_box(f, math::vec3(1.0f, 0.497f, 0.0f));
            f.run_step();
            CONJURE_REQUIRE_OK(f.physics.add_impulse(cart, math::vec3(4.0f, 0.0f, 0.0f)));
            f.run_step();
            CHECK(std::abs(speed_of(f, cart).x - 2.0f) < 0.001f);
            CHECK(std::abs(speed_of(f, crate).x - 2.0f) < 0.001f);
        }
    }

    TEST_CASE("moving_platform - a load between two platforms goes with the one it stands on more squarely") {
        for (const bool rampFirst : {true, false}) {
            CAPTURE(rampFirst);
            core::jobs::job_system jobs = {};
            physics_fixture f(jobs);
            ecs::entity floor = rampFirst ? ecs::NULL_ENTITY : deck(f);
            // Its top leans 40 degrees and touches the ball from the right, still within reach of a load.
            const f32 angle = 0.698f;
            const math::vec3 normal(-std::sin(angle), std::cos(angle), 0.0f);
            const math::vec3 ball(0.0f, 0.499f, 0.0f);
            const auto ramp = f.spawn_box(
              ball - normal * 0.998f, physics::motion_type::KINEMATIC, math::vec3(0.4f, 0.5f, 0.4f)
            );
            CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::local_transform>(ramp)).rotation =
              glm::angleAxis(angle, math::vec3(0.0f, 0.0f, 1.0f));
            if (rampFirst) {
                floor = deck(f);
            }
            REQUIRE((ramp.to_u64() < floor.to_u64()) == rampFirst);
            CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(ramp));
            CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(floor));
            const auto load = f.spawn_sphere(ball);
            physics::physics_material ice = {};
            ice.friction = 0.0f;
            CONJURE_REQUIRE_OK(f.world.add<physics::physics_material>(load, ice));
            CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(ramp, math::vec3(0.0f, 0.0f, -3.0f)));
            move_deck(f, floor, math::vec3(0.0f, 0.0f, 2.0f));
            CHECK(std::abs(speed_of(f, load).z - 2.0f) < 0.05f);
        }
    }

    TEST_CASE("moving_platform - re-enabling assistance starts from the deck's current speed") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto platform = deck(f);
        const auto load = slippery_box(f, math::vec3(0.0f, 0.497f, 0.0f));
        CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(platform));
        const auto id = f.registry.id_of<physics::moving_platform>();
        move_deck(f, platform, math::vec3(2.0f, 0.0f, 0.0f));
        CONJURE_REQUIRE_OK(f.world.set_component_enabled(platform, id, false));
        move_deck(f, platform, math::vec3(-1.0f, 0.0f, 0.0f));
        CHECK(speed_of(f, load).x == doctest::Approx(2.0f));
        CONJURE_REQUIRE_OK(f.world.set_component_enabled(platform, id, true));
        f.run_step();
        CHECK(speed_of(f, load).x == doctest::Approx(2.0f));
        move_deck(f, platform, math::vec3(0.0f));
        CHECK(speed_of(f, load).x == doctest::Approx(3.0f));
    }

    TEST_CASE("moving_platform - teleporting a moving deck under a new load gives no stopping kick") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto platform = deck(f);
        const auto load = slippery_box(f, math::vec3(0.0f, 0.5f, 0.0f));
        const auto other = slippery_box(f, math::vec3(10.0f, 0.5f, 0.0f));
        CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(platform));
        move_deck(f, platform, math::vec3(2.0f, 0.0f, 0.0f));
        math::transform pose = {};
        pose.position = math::vec3(10.0f, -0.5f, 0.0f);
        CONJURE_REQUIRE_OK(f.physics.teleport(platform, pose));
        f.run_step();
        CHECK(std::abs(speed_of(f, other).x) < 0.001f);
        CHECK(speed_of(f, load).x == doctest::Approx(2.0f));
        move_deck(f, platform, math::vec3(-1.0f, 0.0f, 0.0f));
        CHECK(speed_of(f, other).x == doctest::Approx(-1.0f));
    }
}
