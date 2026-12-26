#include "conjure/testing/doctest.h"
#include "physics_test_fixture.h"

#include "conjure/core/json/document.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/math.h"
#include "conjure/ecs/serialization.h"
#include "conjure/physics/components.h"
#include "conjure/physics/contact_events.h"
#include "conjure/scene/components.h"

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

    TEST_CASE("joint - another hinge on a child follows the moving base and releases on losing the holder") {
        for_each_job_mode([](core::jobs::job_system &jobs) {
            physics_fixture f(jobs);
            const auto base = f.spawn_box(math::vec3(3.0f, 0.0f, 0.0f), physics::motion_type::KINEMATIC);
            const auto leaf = f.spawn_box(math::vec3(0.0f));
            const auto pin = f.create_at(math::vec3(19.0f, 0.0f, 0.0f));
            CONJURE_REQUIRE_OK(f.world.add<scene::parent>(pin, scene::parent{leaf}));
            physics::joint hinge = {};
            hinge.body = physics::joint_body::PARENT;
            hinge.other = base;
            hinge.toWorld = false;
            CONJURE_REQUIRE_OK(f.world.add<physics::joint>(pin, hinge));
            f.run_steps(5);
            math::transform pose = {};
            pose.position.x = 4.0f;
            CONJURE_REQUIRE_OK(f.physics.teleport(base, pose));
            f.run_steps(60);
            CHECK(glm::length(f.position_of(leaf) - math::vec3(1.0f, 0.0f, 0.0f)) < 0.025f);
            CONJURE_REQUIRE_OK(f.world.add<scene::inactive>(pin));
            f.run_steps(30);
            CHECK(f.position_of(leaf).y < -0.8f);
        });
    }

    TEST_CASE("joint - switching a sleeping body's partner off wakes it and a missing partner is never world") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto base = f.spawn_box(math::vec3(3.0f), physics::motion_type::STATIC);
        const auto load = f.spawn_box(math::vec3(0.0f));
        auto &body = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(load));
        body.flags |= physics::rigid_body_flags::START_ASLEEP;
        physics::joint hinge = {};
        hinge.toWorld = false;
        hinge.other = base;
        CONJURE_REQUIRE_OK(f.world.add<physics::joint>(load, hinge));
        f.run_step();
        REQUIRE(f.physics.is_sleeping(load));
        SUBCASE("disabled object") {
            CONJURE_REQUIRE_OK(f.world.add<scene::disabled>(base));
            f.run_steps(24);
            CHECK_FALSE(f.physics.has_body(base));
            REQUIRE(f.position_of(load).y < -0.5f);
            CONJURE_REQUIRE_OK(f.world.remove<scene::disabled>(base));
            const f32 height = f.position_of(load).y;
            f.run_steps(30);
            CHECK(std::abs(f.position_of(load).y - height) < 0.02f);
        }
        SUBCASE("disabled rigid body leaves a collider but no joint") {
            CONJURE_REQUIRE_OK(f.world.set_component_enabled(base, f.registry.id_of<physics::rigid_body>(), false));
            f.run_steps(24);
            CHECK(f.physics.has_body(base));
            CHECK(f.position_of(load).y < -0.5f);
        }
        SUBCASE("destroyed and reused") {
            CONJURE_REQUIRE_OK(f.world.destroy_entity(base));
            const auto next = f.spawn_box(math::vec3(3.0f), physics::motion_type::STATIC);
            REQUIRE(next.index == base.index);
            REQUIRE(next != base);
            f.run_steps(24);
            CHECK(f.position_of(load).y < -0.5f);
        }
        SUBCASE("file dropped the other object") {
            hinge.other = ecs::NULL_ENTITY;
            CONJURE_REQUIRE_OK(f.world.set<physics::joint>(load, hinge));
            f.run_steps(24);
            CHECK(f.position_of(load).y < -0.5f);
        }
    }

    TEST_CASE("joint - only the last colliding pair switch restores contact after a cached exit") {
        for_each_job_mode([](core::jobs::job_system &jobs) {
            physics_fixture f(jobs);
            const auto ground = f.spawn_ground();
            const auto load = f.spawn_box(math::vec3(0.0f, 0.49f, 0.0f));
            const auto neighbour = f.spawn_box(math::vec3(3.0f, 0.49f, 0.0f));
            const auto contact = [&](ecs::entity box, physics::contact_kind kind) {
                const auto events = f.physics.contact_events();
                return std::ranges::any_of(events, [&](const auto &event) {
                    return involves(event, ground, box) && event.kind == kind;
                });
            };
            f.run_step();
            REQUIRE(contact(load, physics::contact_kind::ENTER));
            const auto pin = f.create_at(math::vec3(0.0f));
            CONJURE_REQUIRE_OK(f.world.add<scene::parent>(pin, scene::parent{load}));
            physics::joint link = {};
            link.other = ground;
            link.toWorld = false;
            CHECK_FALSE(link.collideConnected);
            CONJURE_REQUIRE_OK(f.world.add<physics::joint>(load, link));
            link.body = physics::joint_body::PARENT;
            CONJURE_REQUIRE_OK(f.world.add<physics::joint>(pin, link));
            f.run_step();
            CHECK(contact(load, physics::contact_kind::EXIT));
            CHECK(contact(neighbour, physics::contact_kind::STAY));
            math::ray ray = {};
            ray.origin.y = 4.0f;
            ray.direction = math::vec3(0.0f, -1.0f, 0.0f);
            const auto hit = f.physics.raycast(ray, 6.0f);
            REQUIRE(hit.has_value());
            CHECK(hit->entity == load);
            CONJURE_REQUIRE_OK(f.world.remove<physics::joint>(load));
            f.run_step();
            CHECK_FALSE(contact(load, physics::contact_kind::ENTER));
            link.collideConnected = true;
            CONJURE_REQUIRE_OK(f.world.set<physics::joint>(pin, link));
            f.run_step();
            CHECK(contact(load, physics::contact_kind::ENTER));
        });
    }

    TEST_CASE("joint - an inactive child stops holding its parent even between push and step") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto load = f.spawn_box(math::vec3(0.0f));
        const auto pin = f.create_at(math::vec3(0.0f));
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(pin, scene::parent{load}));
        physics::joint link = {};
        link.body = physics::joint_body::PARENT;
        CONJURE_REQUIRE_OK(f.world.add<physics::joint>(pin, link));
        f.run_steps(10);
        CHECK(glm::length(f.position_of(load)) < 0.001f);
        f.physics.push_transforms(STEP);
        CONJURE_REQUIRE_OK(f.world.add<scene::inactive>(pin));
        f.physics.step(STEP);
        f.physics.pull_transforms();
        f.physics.collect_contact_events();
        CHECK(f.position_of(load).y < -0.001f);
    }

    TEST_CASE("joint - a speed motor wakes a resting wheel and turns about its local axis in radians per second") {
        for_each_job_mode([](core::jobs::job_system &jobs) {
            physics_fixture f(jobs);
            const auto wheel = f.spawn_box(math::vec3(0.0f));
            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(wheel)).flags |=
              physics::rigid_body_flags::START_ASLEEP;
            physics::joint hub = {};
            hub.drive = physics::joint_drive::SPEED;
            hub.axis = math::vec3(2.0f, 0.0f, 0.0f);
            hub.angularSpeed = 6.0f;
            CONJURE_REQUIRE_OK(f.world.add<physics::joint>(wheel, hub));
            f.run_steps(10);
            CHECK_FALSE(f.physics.is_sleeping(wheel));
            const auto spin = [&]() {
                return CONJURE_REQUIRE_NOT_NULL(f.world.get<const physics::rigid_body>(wheel)).angularVelocity.x;
            };
            CHECK(std::abs(spin() - 6.0f) < 0.05f);
            hub.angularSpeed = -3.0f;
            hub.maxForce = 0.01f;
            CONJURE_REQUIRE_OK(f.world.set<physics::joint>(wheel, hub));
            f.run_steps(12);
            CHECK(spin() > 5.0f);
            hub.maxForce = 0.0f;
            CONJURE_REQUIRE_OK(f.world.set<physics::joint>(wheel, hub));
            f.run_steps(12);
            CHECK(std::abs(spin() + 3.0f) < 0.05f);
        });
    }

    TEST_CASE("joint - a slider lifts fifty kilograms between stops and reverses without rebasing") {
        for_each_job_mode([](core::jobs::job_system &jobs) {
            physics_fixture f(jobs);
            const auto lift = f.spawn_box(math::vec3(0.0f));
            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(lift)).mass = 50.0f;
            physics::joint rail = {};
            rail.kind = physics::joint_kind::SLIDER;
            rail.drive = physics::joint_drive::SPEED;
            rail.speed = 1.0f;
            rail.limits = true;
            rail.maximumTravel = 2.0f;
            CHECK(rail.maxForce == 0.0f);
            CHECK(rail.minimumTravel == 0.0f);
            CONJURE_REQUIRE_OK(f.world.add<physics::joint>(lift, rail));
            CONJURE_REQUIRE_OK(f.physics.add_impulse(lift, math::vec3(40.0f, 0.0f, 5.0f)));
            f.run_steps(60);
            CHECK(glm::length(f.position_of(lift) - math::vec3(0.0f, 1.0f, 0.0f)) < 0.05f);
            f.run_steps(100);
            CHECK(std::abs(f.position_of(lift).y - 2.0f) < 0.05f);
            rail.speed = -1.0f;
            CONJURE_REQUIRE_OK(f.world.set<physics::joint>(lift, rail));
            f.run_steps(45);
            CHECK(std::abs(f.position_of(lift).y - 1.25f) < 0.06f);
            rail.speed = 1.0f;
            rail.maxForce = 100.0f;
            CONJURE_REQUIRE_OK(f.world.set<physics::joint>(lift, rail));
            f.run_steps(60);
            CHECK(std::abs(f.position_of(lift).y) < 0.05f);
        });
    }

    TEST_CASE("joint - a drawer spring returns to its initial position and unsafe rail settings are invalid") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto drawer = f.spawn_box(math::vec3(0.0f));
        physics::joint rail = {};
        rail.kind = physics::joint_kind::SLIDER;
        rail.axis = math::vec3(1.0f, 0.0f, 0.0f);
        rail.drive = physics::joint_drive::SPRING;
        CONJURE_REQUIRE_OK(f.world.add<physics::joint>(drawer, rail));
        CONJURE_REQUIRE_OK(f.physics.add_impulse(drawer, math::vec3(5.0f, 0.0f, 0.0f)));
        f.run_steps(6);
        CHECK(f.position_of(drawer).x > 0.05f);
        f.run_steps(90);
        CHECK(glm::length(f.position_of(drawer)) < 0.01f);
        rail.minimumTravel = 0.5f;
        CHECK_FALSE(rail.valid());
        rail.minimumTravel = -1.0f;
        rail.maximumTravel = -0.5f;
        CHECK_FALSE(rail.valid());
        rail.maximumTravel = 0.5f;
        CHECK(rail.valid());
        rail.speed = 1.0e30f;
        CHECK_FALSE(rail.valid());
    }

    TEST_CASE("joint - a weld preserves the initial offset and locks the last rotation axis") {
        for_each_job_mode([](core::jobs::job_system &jobs) {
            physics_fixture f(jobs);
            const auto frame = f.spawn_box(math::vec3(2.0f, 0.0f, 0.0f), physics::motion_type::KINEMATIC);
            const auto crate = f.spawn_box(math::vec3(0.0f));
            physics::joint weld = {};
            weld.kind = physics::joint_kind::FIXED;
            weld.toWorld = false;
            weld.other = frame;
            CONJURE_REQUIRE_OK(f.world.add<physics::joint>(crate, weld));
            f.run_step();
            math::transform pose = {};
            pose.position = math::vec3(2.0f, 1.0f, 0.0f);
            CONJURE_REQUIRE_OK(f.physics.teleport(frame, pose));
            CONJURE_REQUIRE_OK(f.physics.add_angular_impulse(crate, math::vec3(0.0f, 0.5f, 0.0f)));
            f.run_steps(60);
            CHECK(glm::length(f.position_of(crate) - math::vec3(0.0f, 1.0f, 0.0f)) < 0.02f);
            const auto end = f.physics.body_pose(crate);
            REQUIRE(end.has_value());
            CHECK(std::abs(end->rotation.w) > 0.999f);
        });
    }

    TEST_CASE("joint - a world rope takes up slack and a spring stretches from its rest length") {
        for_each_job_mode([](core::jobs::job_system &jobs) {
            physics_fixture f(jobs);
            const auto sign = f.spawn_box(math::vec3(0.0f));
            physics::joint rope = {};
            rope.kind = physics::joint_kind::DISTANCE;
            CHECK(rope.minimumLength == 0.0f);
            CHECK(rope.maximumLength == 1.0f);
            CHECK(rope.worldOffset == math::vec3(0.0f, 1.0f, 0.0f));
            rope.anchor.y = 0.25f;
            rope.worldOffset.y = 0.5f;
            CONJURE_REQUIRE_OK(f.world.add<physics::joint>(sign, rope));
            f.run_steps(10);
            CHECK(f.position_of(sign).y < -0.08f);
            CHECK(f.position_of(sign).y > -0.22f);
            f.run_steps(60);
            CHECK(std::abs(f.position_of(sign).y + 0.5f) < 0.02f);
            rope.minimumLength = 1.0f;
            rope.spring = true;
            CONJURE_REQUIRE_OK(f.world.set<physics::joint>(sign, rope));
            f.run_steps(90);
            // 9.81 / (2 pi f)^2 with a 2 Hz spring.
            CHECK(std::abs(f.position_of(sign).y + 0.562f) < 0.016f);
            rope.spring = false;
            CONJURE_REQUIRE_OK(f.world.set<physics::joint>(sign, rope));
            f.run_steps(90);
            CHECK(std::abs(f.position_of(sign).y + 0.5f) < 0.01f);
        });
    }

    TEST_CASE("joint - three sleeping links wake and fall when their anchor is removed") {
        for_each_job_mode([](core::jobs::job_system &jobs) {
            physics_fixture f(jobs);
            const auto hook = f.spawn_box(math::vec3(0.0f, 4.25f, 0.0f), physics::motion_type::STATIC);
            const auto link = [&](ecs::entity above, f32 height) {
                const auto load = f.spawn_box(math::vec3(0.0f, height, 0.0f), physics::motion_type::DYNAMIC,
                  math::vec3(0.1f));
                auto &body = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(load));
                body.flags |= physics::rigid_body_flags::START_ASLEEP;
                physics::joint chain = {};
                chain.kind = physics::joint_kind::DISTANCE;
                chain.other = above;
                chain.toWorld = false;
                chain.otherAnchor.y = -0.25f;
                CONJURE_REQUIRE_OK(f.world.add<physics::joint>(load, chain));
                return load;
            };
            const auto top = link(hook, 3.0f);
            const auto middle = link(top, 1.75f);
            const auto bottom = link(middle, 0.5f);
            f.run_steps(5);
            for (const auto load : {top, middle, bottom}) {
                REQUIRE(f.settled(load));
            }
            CONJURE_REQUIRE_OK(f.world.destroy_entity(hook));
            f.run_steps(30);
            for (const auto load : {top, middle, bottom}) {
                CHECK_FALSE(f.physics.is_sleeping(load));
            }
            CHECK(f.position_of(top).y < 2.1f);
            CHECK(f.position_of(middle).y < 0.85f);
            CHECK(f.position_of(bottom).y < -0.4f);
        });
    }

    TEST_CASE("joint - a second anchor uses the partner scale and the lengths reject impossible rods") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto hook = f.spawn_box(math::vec3(0.0f, 3.0f, 0.0f), physics::motion_type::STATIC);
        CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::local_transform>(hook)).scale = math::vec3(2.0f);
        const auto load = f.spawn_box(math::vec3(0.0f, 1.5f, 0.0f));
        physics::joint tie = {};
        tie.kind = physics::joint_kind::DISTANCE;
        tie.other = hook;
        tie.toWorld = false;
        tie.otherAnchor.y = -0.5f;
        CONJURE_REQUIRE_OK(f.world.add<physics::joint>(load, tie));
        f.run_steps(90);
        CHECK(std::abs(f.position_of(load).y - 1.0f) < 0.02f);
        tie.spring = true;
        CHECK_FALSE(tie.valid());
        tie.minimumLength = tie.maximumLength;
        CHECK(tie.valid());
        tie.minimumLength = 2.0f;
        CHECK_FALSE(tie.valid());
        tie.spring = false;
        CHECK_FALSE(tie.valid());
        tie.minimumLength = 0.0f;
        tie.maximumLength = 0.0f;
        CHECK_FALSE(tie.valid());
        tie.minimumLength = -1.0f;
        tie.maximumLength = 1.0f;
        CHECK_FALSE(tie.valid());
    }

    TEST_CASE("joint - live placement keeps the starting end and follows the moving end until disconnected") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto load = f.spawn_box(math::vec3(0.0f));
        physics::joint rope = {};
        rope.kind = physics::joint_kind::DISTANCE;
        rope.worldOffset.y = 0.5f;
        CONJURE_REQUIRE_OK(f.world.add<physics::joint>(load, rope));
        CHECK_FALSE(f.physics.joint_pose(load).has_value());
        f.run_steps(10);
        const auto frame = f.physics.joint_pose(load);
        REQUIRE(frame.has_value());
        CHECK(frame->pivot.y < -0.08f);
        CHECK(frame->pivot == f.position_of(load));
        CHECK(std::abs(frame->origin.y - 0.5f) < 0.001f);
        CHECK(frame->axis == math::vec3(0.0f, 1.0f, 0.0f));
        CHECK(frame->normal == math::vec3(1.0f, 0.0f, 0.0f));
        CONJURE_REQUIRE_OK(f.world.remove<physics::joint>(load));
        CHECK_FALSE(f.physics.joint_pose(load).has_value());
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
