#include "conjure/testing/doctest.h"
#include "physics_test_fixture.h"

#include "conjure/testing/allocation_scope.h"

#include "conjure/core/hash.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/math.h"
#include "conjure/ecs/serialization.h"
#include "conjure/physics/components.h"
#include "conjure/physics/contact_events.h"
#include "conjure/scene/components.h"

#include <algorithm>
#include <cmath>
#include <span>
#include <type_traits>
#include <vector>

using namespace conjure;
using namespace physics_test;

TEST_SUITE("physics/joints") {

    TEST_CASE("regression - #482 both rounded endpoints put their anchors in world space") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto load = f.spawn_box(math::vec3(0.0f));
        const auto hook = f.spawn_box(math::vec3(0.0f, 3.0f, 0.0f), physics::motion_type::STATIC);
        const math::quat typed(0.707f, 0.0f, 0.0f, 0.707f);
        for (const auto entity : {load, hook}) {
            CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::local_transform>(entity)).rotation = typed;
        }
        physics::joint link = {};
        link.kind = physics::joint_kind::DISTANCE;
        link.toWorld = false;
        link.other = hook;
        link.anchor = math::vec3(1.0f, 0.0f, 0.0f);
        link.otherAnchor = -link.anchor;
        CONJURE_REQUIRE_OK(f.world.add<physics::joint>(load, link));
        f.physics.push_transforms(STEP);
        const auto pose = f.physics.joint_pose(load);
        REQUIRE(pose.has_value());
        CHECK(glm::length(pose->pivot - math::vec3(0.0f, 1.0f, 0.0f)) < 1.0e-5f);
        CHECK(glm::length(pose->origin - math::vec3(0.0f, 2.0f, 0.0f)) < 1.0e-5f);
    }

    TEST_CASE("joint - releasing either endpoint order leaves no dangling holder") {
        core::jobs::job_system jobs = {};
        for (const bool frameFirst : {true, false}) {
            CAPTURE(frameFirst);
            physics_fixture f(jobs);
            const auto first = f.spawn_box(math::vec3(0.0f));
            const auto second = f.spawn_box(math::vec3(3.0f));
            REQUIRE(first.to_u64() < second.to_u64());
            const auto frame = frameFirst ? first : second;
            const auto door = frameFirst ? second : first;
            physics::joint link = {};
            link.other = frame;
            link.toWorld = false;
            CONJURE_REQUIRE_OK(f.world.add<physics::joint>(door, link));
            f.run_step();
            REQUIRE(f.physics.joint_pose(door).has_value());
            CONJURE_REQUIRE_OK(f.world.destroy_entity(frame));
            CHECK_FALSE(f.physics.joint_pose(door).has_value());
            f.run_step();
            CHECK_FALSE(f.physics.joint_pose(door).has_value());
        }
    }

    TEST_CASE("joint - a lift at 0.05 metres per second keeps moving for two seconds") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto lift = f.spawn_box(math::vec3(0.0f));
        physics::joint motor = {};
        motor.kind = physics::joint_kind::SLIDER;
        motor.drive = physics::joint_drive::SPEED;
        motor.speed = 0.05f;
        CONJURE_REQUIRE_OK(f.world.add<physics::joint>(lift, motor));
        f.run_steps(120);
        CHECK_FALSE(f.physics.is_sleeping(lift));
        CHECK(f.position_of(lift).y == doctest::Approx(0.1f).epsilon(0.05));
    }

    TEST_CASE("joint - slow speed drives finish their travel and can sleep at the stop") {
        core::jobs::job_system jobs = {};
        for (const bool slider : {false, true}) {
            CAPTURE(slider);
            physics_fixture f(jobs);
            const auto load = f.spawn_box(math::vec3(0.0f));
            physics::joint motor = {};
            motor.kind = slider ? physics::joint_kind::SLIDER : physics::joint_kind::HINGE;
            motor.drive = physics::joint_drive::SPEED;
            motor.speed = 0.025f;
            motor.angularSpeed = 0.025f;
            motor.limits = true;
            motor.maximumTravel = 0.08f;
            motor.maximumAngle = 0.08f;
            CONJURE_REQUIRE_OK(f.world.add<physics::joint>(load, motor));
            f.run_steps(120);
            REQUIRE_FALSE(f.physics.is_sleeping(load));
            const auto travel = [&]() {
                const auto &pose = CONJURE_REQUIRE_NOT_NULL(f.world.get<const scene::local_transform>(load));
                return slider ? pose.position.y : 2.0f * std::asin(pose.rotation.y);
            };
            CHECK(travel() == doctest::Approx(0.05f).epsilon(0.05));
            f.run_steps(180);
            CHECK(travel() == doctest::Approx(0.08f).epsilon(0.04));
            CHECK(f.physics.is_sleeping(load));
        }
    }

    TEST_CASE("joint - moving a static hook wakes its distant sleeping load") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto hook = f.spawn_box(math::vec3(0.0f, 3.0f, 0.0f), physics::motion_type::STATIC);
        const auto load = f.spawn_box(math::vec3(0.0f));
        CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(load)).flags |=
          physics::rigid_body_flags::START_ASLEEP;
        physics::joint link = {};
        link.toWorld = false;
        link.other = hook;
        link.kind = physics::joint_kind::DISTANCE;
        link.maximumLength = 3.0f;
        CONJURE_REQUIRE_OK(f.world.add<physics::joint>(load, link));
        f.run_steps(3);
        REQUIRE(f.settled(load));
        const math::vec3 raised(0.0f, 4.0f, 0.0f);
        SUBCASE("transform") {
            CONJURE_REQUIRE_OK(f.world.set<scene::local_transform>(hook, at(raised)));
        }
        SUBCASE("Teleport") {
            math::transform pose = {};
            pose.position = raised;
            CONJURE_REQUIRE_OK(f.physics.teleport(hook, pose));
        }
        f.run_step();
        CHECK_FALSE(f.physics.is_sleeping(load));
        f.run_steps(30);
        CHECK(f.position_of(load).y > 0.9f);
    }

    TEST_CASE("joint - connecting a strained distance link wakes sleeping ends but a taut one may rest") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto a = f.spawn_box(math::vec3(0.0f));
        const auto b = f.spawn_box(math::vec3(3.0f, 0.0f, 0.0f));
        for (const auto load : {a, b}) {
            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(load)).flags |=
              physics::rigid_body_flags::START_ASLEEP;
        }
        f.run_steps(2);
        REQUIRE(f.settled(a));
        REQUIRE(f.settled(b));
        physics::joint link = {};
        link.kind = physics::joint_kind::DISTANCE;
        link.toWorld = false;
        link.other = b;
        SUBCASE("stretched rope") {
            link.maximumLength = 1.0f;
        }
        SUBCASE("compressed rod") {
            link.minimumLength = 4.0f;
            link.maximumLength = 4.0f;
        }
        SUBCASE("within one millimetre at the anchors") {
            link.anchor.x = 1.0f;
            link.otherAnchor.x = -0.9995f;
        }
        CONJURE_REQUIRE_OK(f.world.add<physics::joint>(a, link));
        f.run_step();
        CHECK(f.physics.is_sleeping(a) == (link.anchor.x != 0.0f));
        CHECK(f.physics.is_sleeping(b) == (link.anchor.x != 0.0f));
    }

    TEST_CASE("joint - a half-open door keeps its original stops and closing pose across switches") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto frame = f.spawn_box(math::vec3(2.0f, 0.0f, 0.0f), physics::motion_type::STATIC);
        const auto door = f.spawn_box(math::vec3(0.0f));
        physics::joint hinge = {};
        hinge.toWorld = false;
        hinge.other = frame;
        hinge.limits = true;
        hinge.minimumAngle = 0.0f;
        hinge.maximumAngle = 1.0f;
        CONJURE_REQUIRE_OK(f.world.add<physics::joint>(door, hinge));
        f.run_step();
        math::transform opened = {};
        opened.rotation = glm::angleAxis(0.5f, hinge.axis);
        CONJURE_REQUIRE_OK(f.physics.teleport(door, opened));
        f.run_step();
        const auto angle = [&]() {
            const auto pose = f.physics.body_pose(door);
            REQUIRE(pose.has_value());
            return 2.0f * std::asin(pose->rotation.y);
        };
        REQUIRE(std::abs(angle() - 0.5f) < 0.01f);
        SUBCASE("door") {
            CONJURE_REQUIRE_OK(f.world.add<scene::disabled>(door));
            f.run_step();
            CONJURE_REQUIRE_OK(f.world.remove<scene::disabled>(door));
        }
        SUBCASE("door and frame") {
            CONJURE_REQUIRE_OK(f.world.add<scene::inactive>(frame));
            CONJURE_REQUIRE_OK(f.world.add<scene::inactive>(door));
            f.run_step();
            CONJURE_REQUIRE_OK(f.world.remove<scene::inactive>(door));
            CONJURE_REQUIRE_OK(f.world.remove<scene::inactive>(frame));
        }
        SUBCASE("joint or rigid body") {
            ecs::component_id id = {};
            SUBCASE("joint") {
                id = f.registry.id_of<physics::joint>();
            }
            SUBCASE("rigid body") {
                id = f.registry.id_of<physics::rigid_body>();
            }
            CONJURE_REQUIRE_OK(f.world.set_component_enabled(door, id, false));
            f.run_step();
            CONJURE_REQUIRE_OK(f.world.set_component_enabled(door, id, true));
        }
        hinge.drive = physics::joint_drive::SPEED;
        hinge.angularSpeed = 1.0f;
        CONJURE_REQUIRE_OK(f.world.set<physics::joint>(door, hinge));
        f.run_steps(80);
        CHECK(std::abs(angle() - 1.0f) < 0.025f);
        hinge.drive = physics::joint_drive::SPRING;
        CONJURE_REQUIRE_OK(f.world.set<physics::joint>(door, hinge));
        f.run_steps(120);
        CHECK(std::abs(angle()) < 0.02f);
    }

    TEST_CASE("joint - a switched slider keeps axial travel but rebases a sideways displacement or twist") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto drawer = f.spawn_box(math::vec3(0.0f));
        physics::joint rail = {};
        rail.kind = physics::joint_kind::SLIDER;
        rail.limits = true;
        CONJURE_REQUIRE_OK(f.world.add<physics::joint>(drawer, rail));
        f.run_step();
        CONJURE_REQUIRE_OK(f.world.add<scene::disabled>(drawer));
        f.run_step();
        auto pose = at(math::vec3(0.0f, 0.5f, 0.0f));
        bool rebase = false;
        SUBCASE("axial") {
            pose.position.x = 0.005f;
        }
        SUBCASE("sideways") {
            pose.position.x = 0.02f;
            rebase = true;
        }
        SUBCASE("twist") {
            pose.rotation = glm::angleAxis(math::radians(2.0f), rail.axis);
            rebase = true;
        }
        CONJURE_REQUIRE_OK(f.world.set<scene::local_transform>(drawer, pose));
        CONJURE_REQUIRE_OK(f.world.remove<scene::disabled>(drawer));
        f.physics.push_transforms(STEP);
        const auto shown = f.physics.joint_pose(drawer);
        REQUIRE(shown.has_value());
        CHECK(std::abs(shown->origin.y - (rebase ? 0.5f : 0.0f)) < 0.001f);
    }

    TEST_CASE("joint - hinge ignores twist while a weld needs the full frame to fit") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto load = f.spawn_box(math::vec3(0.0f));
        physics::joint link = {};
        auto axis = link.axis;
        SUBCASE("hinge twist") {
            link.limits = true;
        }
        SUBCASE("hinge tilt") {
            axis = math::vec3(1.0f, 0.0f, 0.0f);
        }
        SUBCASE("weld twist") {
            link.kind = physics::joint_kind::FIXED;
        }
        CONJURE_REQUIRE_OK(f.world.add<physics::joint>(load, link));
        f.run_step();
        CONJURE_REQUIRE_OK(f.world.add<scene::disabled>(load));
        auto pose = at(math::vec3(0.005f, 0.0f, 0.0f));
        pose.rotation = glm::angleAxis(math::radians(2.0f), axis);
        CONJURE_REQUIRE_OK(f.world.set<scene::local_transform>(load, pose));
        CONJURE_REQUIRE_OK(f.world.remove<scene::disabled>(load));
        f.physics.push_transforms(STEP);
        const auto shown = f.physics.joint_pose(load);
        REQUIRE(shown.has_value());
        CHECK(std::abs(shown->origin.x - (link.limits ? 0.0f : 0.005f)) < 0.001f);
    }

    TEST_CASE("joint - a fast hinge raises the angular cap and restores it on release") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto wheel = f.spawn_box(math::vec3(0.0f));
        physics::joint hub = {};
        hub.drive = physics::joint_drive::SPEED;
        hub.angularSpeed = -100.0f;
        const auto spin = [&]() {
            return CONJURE_REQUIRE_NOT_NULL(f.world.get<const physics::rigid_body>(wheel)).angularVelocity.y;
        };
        CONJURE_REQUIRE_OK(f.world.add<physics::joint>(wheel, hub));
        f.run_steps(6);
        CHECK(std::abs(spin() + 100.0f) < 0.5f);
        hub.angularSpeed = 120.0f;
        CONJURE_REQUIRE_OK(f.world.set<physics::joint>(wheel, hub));
        f.run_steps(6);
        CHECK(std::abs(spin() - 120.0f) < 0.5f);
        CONJURE_REQUIRE_OK(f.world.remove<physics::joint>(wheel));
        f.run_step();
        CHECK(spin() < 48.0f);
        CHECK(spin() > 46.0f);
    }

    TEST_CASE("joint - tuning a live drive and its stops leaves the solver allocation in place") {
        core::jobs::job_system jobs = {};
        using kind_type = physics::joint_kind;
        for (const auto kind : {kind_type::HINGE, kind_type::SLIDER, kind_type::DISTANCE}) {
            physics_fixture f(jobs);
            const auto load = f.spawn_box(math::vec3(0.0f));
            physics::joint link = {};
            link.kind = kind;
            link.minimumLength = 1.0f;
            CONJURE_REQUIRE_OK(f.world.add<physics::joint>(load, link));
            f.run_steps(10);
            for (int step = 0; step < 12; ++step) {
                link.limits = step % 2 == 0;
                link.drive = step < 6 ? physics::joint_drive::SPEED : physics::joint_drive::SPRING;
                link.angularSpeed += 0.1f;
                link.speed += 0.1f;
                link.frequency += 0.1f;
                link.damping += 0.01f;
                link.maxForce = link.limits ? 2.0f : 0.0f;
                link.maximumTravel += 0.01f;
                link.maximumAngle += 0.01f;
                link.maximumLength += 0.01f;
                link.minimumLength = link.maximumLength;
                link.spring = link.limits;
                CONJURE_REQUIRE_OK(f.world.set<physics::joint>(load, link));
                CONJURE_CHECK_NO_ALLOCATIONS(f.physics.push_transforms(STEP));
                f.physics.step(STEP);
                f.physics.pull_transforms();
                f.physics.collect_contact_events();
            }
            if (kind == physics::joint_kind::DISTANCE) {
                f.run_steps(80);
                CHECK(std::abs(f.position_of(load).y + 0.12f) < 0.02f);
            }
        }
    }

    TEST_CASE("joint - alternating collision permission leaves other contacts intact") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto floor = f.spawn_ground();
        const auto box = f.spawn_box(math::vec3(0.0f, 0.49f, 0.0f));
        const auto second = f.spawn_box(math::vec3(2.0f, 0.49f, 0.0f));
        f.run_step();
        physics::joint joint = {};
        joint.other = floor;
        joint.toWorld = false;
        CONJURE_REQUIRE_OK(f.world.add<physics::joint>(box, joint));
        for (int i = 0; i < 6; ++i) {
            joint.collideConnected = i % 2 != 0;
            CONJURE_REQUIRE_OK(f.world.set<physics::joint>(box, joint));
            f.run_step();
            const auto count = [&](ecs::entity load, physics::contact_kind kind) {
                return std::ranges::count_if(f.physics.contact_events(), [&](const auto &event) {
                    return involves(event, floor, load) && event.kind == kind;
                });
            };
            using phase = physics::contact_kind;
            CHECK(count(box, joint.collideConnected ? phase::ENTER : phase::EXIT) == 1);
            CHECK(count(second, phase::STAY) == 1);
        }
    }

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

    TEST_CASE("joint - a driven door that waited at its stop turns back at once") {
        for_each_job_mode([](core::jobs::job_system &jobs) {
            physics_fixture f(jobs);
            const auto door = f.spawn_box(math::vec3(0.0f));
            physics::joint hinge = {};
            hinge.anchor.x = -0.5f;
            hinge.limits = true;
            hinge.minimumAngle = 0.0f;
            hinge.maximumAngle = 0.6f;
            hinge.drive = physics::joint_drive::SPEED;
            hinge.angularSpeed = 1.0f;
            CONJURE_REQUIRE_OK(f.world.add<physics::joint>(door, hinge));
            f.run_steps(60);
            const f32 open = f.position_of(door).z;
            REQUIRE(open < -0.25f);
            hinge.angularSpeed = -1.0f;
            CONJURE_REQUIRE_OK(f.world.set<physics::joint>(door, hinge));
            f.run_steps(6);
            // A tenth of a radian back on an arm of half a metre.
            CHECK(f.position_of(door).z > open + 0.03f);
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

    TEST_CASE("joint - driven chains and their release repeat at every collision step count [parallel]") {
        const auto simulate = [](core::jobs::job_system &jobs, u32 collisionSteps) {
            auto settings = test_settings();
            settings.collisionSteps = collisionSteps;
            physics_fixture f(jobs, settings);
            const auto floor = f.spawn_ground();
            REQUIRE_FALSE(floor.is_null());
            std::vector<ecs::entity> links = {};
            for (u32 column = 0; column < 6; ++column) {
                for (u32 tier = 0; tier < 4; ++tier) {
                    const auto box = f.spawn_box(
                      math::vec3(3.0f * static_cast<f32>(column), 6.0f - 1.5f * static_cast<f32>(tier), 0.0f)
                    );
                    physics::joint link = {};
                    if (tier == 0) {
                        link.drive = physics::joint_drive::SPEED;
                        link.angularSpeed = 2.0f;
                    } else {
                        link.toWorld = false;
                        link.other = links.back();
                        link.kind = tier == 2 ? physics::joint_kind::FIXED : physics::joint_kind::HINGE;
                        link.anchor.y = 0.75f;
                    }
                    CONJURE_REQUIRE_OK(f.world.add<physics::joint>(box, link));
                    links.push_back(box);
                }
            }

            // Release alternate columns. The free ends hit the floor while the others keep turning.
            std::vector<u64> frames = {};
            bool landed = false;
            for (u32 step = 0; step < 60; ++step) {
                if (step == 8) {
                    const auto id = f.registry.id_of<physics::joint>();
                    for (usize i = 0; i < links.size(); i += 8) {
                        CONJURE_REQUIRE_OK(f.world.set_component_enabled(links[i], id, false));
                    }
                }
                f.run_step();
                u64 digest = core::hash::FNV1A64_OFFSET_BASIS;
                const auto append = [&](const auto &value) {
                    digest = core::hash::fnv1a64(std::as_bytes(std::span(&value, 1)), digest);
                };
                for (usize i = 0; i < links.size(); ++i) {
                    const auto entity = links[i];
                    const auto pose = f.physics.body_pose(entity);
                    REQUIRE(pose.has_value());
                    const auto &body = CONJURE_REQUIRE_NOT_NULL(f.world.get<const physics::rigid_body>(entity));
                    append(entity);
                    append(pose->position);
                    append(pose->rotation);
                    append(body.linearVelocity);
                    append(body.angularVelocity);
                    append(body.isSleeping);
                    if (step == 7 && i % 4 == 0) {
                        CHECK(body.angularVelocity.y > 1.0f);
                    }
                    const auto frame = f.physics.joint_pose(entity);
                    REQUIRE(frame.has_value() == (step < 8 || i % 8 != 0));
                    append(frame.has_value());
                    if (frame.has_value()) {
                        append(frame->pivot);
                        append(frame->origin);
                        append(frame->axis);
                        append(frame->normal);
                    }
                }
                for (const auto &event : f.physics.contact_events()) {
                    append(event);
                    landed = landed || event.a == floor || event.b == floor;
                }
                frames.push_back(digest);
            }
            CHECK(landed);
            CHECK(f.physics.stats().droppedContactEvents == 0);
            CHECK(f.physics.stats().updateErrors == 0);
            return frames;
        };

        core::jobs::job_system inlineJobs = {};
        core::jobs::job_system parallelJobs = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = parallel_worker_count();
        REQUIRE(parallelJobs.start(desc).has_value());
        for (const u32 steps : {1u, 2u, 4u}) {
            CAPTURE(steps);
            const auto first = simulate(inlineJobs, steps);
            const auto second = simulate(inlineJobs, steps);
            const auto workers = simulate(parallelJobs, steps);
            const auto repeat = simulate(parallelJobs, steps);
            for (usize frame = 0; frame < first.size(); ++frame) {
                CAPTURE(frame);
                CHECK(first[frame] == second[frame]);
                CHECK(first[frame] == workers[frame]);
                CHECK(workers[frame] == repeat[frame]);
            }
        }
        parallelJobs.stop();
    }

    TEST_CASE("joint - a thousand awake or sleeping hinges allocate nothing in warmed steps [parallel]") {
        for_each_job_mode([](core::jobs::job_system &jobs) {
            for (const bool asleep : {false, true}) {
                CAPTURE(asleep);
                auto settings = test_settings();
                settings.allowSleeping = asleep;
                settings.gravity = math::vec3(0.0f);
                physics_fixture f(jobs, settings);
                std::vector<ecs::entity> pins = {};
                for (u32 i = 0; i < 1000; ++i) {
                    const auto box = f.spawn_box(
                      math::vec3(2.0f * static_cast<f32>(i % 40), 0.0f, 2.0f * static_cast<f32>(i / 40))
                    );
                    if (asleep) {
                        CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(box)).flags |=
                          physics::rigid_body_flags::START_ASLEEP;
                    }
                    CONJURE_REQUIRE_OK(f.world.add<physics::joint>(box, physics::joint{}));
                    pins.push_back(box);
                }
                f.run_steps(10);
                REQUIRE(f.physics.active_body_count() == (asleep ? 0u : 1000u));
                u64 allocations = 0;
                {
                    testing::allocation_scope scope = {};
                    f.run_steps(10);
                    allocations = scope.allocation_count();
                }
                CHECK(allocations == 0);
                const auto stats = f.physics.stats();
                CHECK(stats.activeBodies == (asleep ? 0u : 1000u));
                CHECK(stats.tempAllocatorOverflows == 0);
                CHECK(stats.jobPoolGrowths == 0);
                CHECK(stats.updateErrors == 0);
                for (const auto box : pins) {
                    REQUIRE(f.physics.joint_pose(box).has_value());
                }
            }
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
