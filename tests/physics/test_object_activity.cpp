#include "conjure/testing/doctest.h"

#include "determinism_scenario.h"
#include "drawn_poses.h"
#include "physics_test_fixture.h"

#include "conjure/core/hash.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/math/ray.h"
#include "conjure/physics/character_controller.h"
#include "conjure/physics/components.h"
#include "conjure/physics/contact_events.h"
#include "conjure/physics/physics_error.h"
#include "conjure/physics/queries.h"
#include "conjure/scene/components.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_serializer.h"

#include <cmath>
#include <span>
#include <vector>

using namespace conjure;
using namespace physics_test;

namespace {

    // Use scene::set_enabled throughout: the child keeps its own switch when its parent changes.
    [[nodiscard]] ecs::entity switch_for(drawn_poses &view, ecs::entity object) {
        ecs::entity target = object;
        SUBCASE("switch the object") {}
        SUBCASE("switch its parent") {
            target = view.create_at(math::vec3(0.0f));
            CONJURE_REQUIRE_OK(view.scene.set_parent(object, target));
        }
        return target;
    }

    void add_moving_box(ecs::world &world, ecs::entity object) {
        physics::rigid_body body = {};
        body.gravityFactor = 0.0f;
        body.linearDamping = 0.0f;
        body.linearVelocity.x = 3.0f;
        CONJURE_REQUIRE_OK(world.add<physics::rigid_body>(object, body));
        CONJURE_REQUIRE_OK(world.add<physics::box_collider>(object));
    }

    [[nodiscard]] ecs::entity hit_at(const physics_fixture &fixture, f32 x) {
        const math::ray down = {math::vec3(x, 5.0f, 0.0f), math::vec3(0.0f, -1.0f, 0.0f)};
        const auto hit = fixture.physics.raycast(down, 10.0f);
        return hit.has_value() ? hit->entity : ecs::NULL_ENTITY;
    }

    void check_one_event(
      const physics_fixture &fixture,
      ecs::entity first,
      ecs::entity second,
      physics::contact_kind kind
    ) {
        const auto events = fixture.physics.contact_events();
        REQUIRE(events.size() == 1);
        CHECK(involves(events.front(), first, second));
        CHECK(events.front().kind == kind);
    }
}

TEST_SUITE("physics/object_activity") {

    TEST_CASE("regression - #428 a parked body stays out while off and takes its first collider when on") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        drawn_poses view(fixture);
        const ecs::entity box = view.create_at(math::vec3(0.0f));
        const ecs::entity target = switch_for(view, box);
        CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(box));
        fixture.run_step();
        CHECK(fixture.physics.stats().bodiesWithoutShape == 1);
        CONJURE_REQUIRE_OK(view.scene.set_enabled(target, false));
        CHECK(fixture.physics.stats().bodiesWithoutShape == 0);
        CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(box));
        fixture.run_step();
        CHECK_FALSE(fixture.physics.has_body(box));
        CHECK_FALSE(fixture.world.has<scene::interpolated_transform>(box));
        CONJURE_REQUIRE_OK(view.scene.set_enabled(target, true));
        fixture.run_step();
        CHECK(fixture.physics.has_body(box));
        CHECK(fixture.position_of(box).y < 0.0f);
    }

    TEST_CASE("regression - #428 switching off after the step keeps completed contacts and ends the trigger once") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        drawn_poses view(fixture);
        const ecs::entity sensor = view.create_at(math::vec3(0.0f));
        const ecs::entity target = switch_for(view, sensor);
        physics::box_collider trigger = {};
        trigger.isTrigger = true;
        CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(sensor, trigger));
        const ecs::entity mover = view.create_at(math::vec3(0.0f));
        add_moving_box(fixture.world, mover);
        fixture.physics.push_transforms(STEP);
        fixture.physics.step(STEP);
        CONJURE_REQUIRE_OK(view.scene.set_enabled(target, false));
        fixture.physics.pull_transforms();
        fixture.physics.collect_contact_events();
        check_one_event(fixture, sensor, mover, physics::contact_kind::TRIGGER_ENTER);
        fixture.run_step();
        check_one_event(fixture, sensor, mover, physics::contact_kind::TRIGGER_EXIT);
        CHECK_FALSE(fixture.physics.has_body(sensor));
        fixture.run_step();
        CHECK(fixture.physics.contact_events().empty());
        CONJURE_REQUIRE_OK(view.scene.set_enabled(target, true));
        fixture.run_step();
        check_one_event(fixture, sensor, mover, physics::contact_kind::TRIGGER_ENTER);
    }

    TEST_CASE("regression - #428 a floor switched off ends contact and wakes a resting box") {
        const auto check = [](bool asleep) {
            core::jobs::job_system jobs = {};
            physics_fixture fixture(jobs);
            drawn_poses view(fixture);
            const ecs::entity floor = view.create_at(math::vec3(0.0f, -0.5f, 0.0f));
            const ecs::entity target = switch_for(view, floor);
            CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(floor));
            const ecs::entity box = view.create_at(math::vec3(0.0f, 0.5f, 0.0f));
            CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(box));
            CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(box));
            fixture.run_step();
            check_one_event(fixture, floor, box, physics::contact_kind::ENTER);
            if (asleep) {
                fixture.run_steps(180);
                CHECK(fixture.settled(box));
            }
            CONJURE_REQUIRE_OK(view.scene.set_enabled(target, false));
            fixture.run_step();
            if (!asleep) {
                check_one_event(fixture, floor, box, physics::contact_kind::EXIT);
            }
            CHECK_FALSE(fixture.physics.is_sleeping(box));
            fixture.run_steps(40);
            CHECK(fixture.position_of(box).y < -1.0f);
        };
        SUBCASE("while touching") {
            check(false);
        }
        SUBCASE("after the box has gone to sleep") {
            check(true);
        }
    }

    TEST_CASE("regression - #428 the pull leaves a switched-off platform's stored velocity alone") {
        const auto check = [](bool frozen) {
            core::jobs::job_system jobs = {};
            physics_fixture fixture(jobs);
            drawn_poses view(fixture);
            const ecs::entity plate = view.create_at(math::vec3(0.0f));
            const ecs::entity toggle = switch_for(view, plate);
            physics::rigid_body body = {};
            if (frozen) {
                body.motionType = physics::motion_type::STATIC;
                body.linearVelocity.x = 2.0f;
            } else {
                body.motionType = physics::motion_type::KINEMATIC;
                body.flags |= physics::rigid_body_flags::KINEMATIC_MOVES_WITH_TRANSFORM;
            }
            CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(plate, body));
            CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(plate));
            if (!frozen) {
                fixture.run_step();
                view.move_to(plate, math::vec3(0.1f, 0.0f, 0.0f));
            }
            fixture.physics.push_transforms(STEP);
            fixture.physics.step(STEP);
            CONJURE_REQUIRE_OK(view.scene.set_enabled(toggle, false));
            CONJURE_REQUIRE_NOT_NULL(fixture.world.get<physics::rigid_body>(plate)).linearVelocity.x = 3.0f;
            fixture.physics.pull_transforms();
            const auto &stored = CONJURE_REQUIRE_NOT_NULL(fixture.world.get<physics::rigid_body>(plate));
            CHECK(stored.linearVelocity.x == 3.0f);
        };
        SUBCASE("the platform follows its transform") {
            check(false);
        }
        SUBCASE("a static platform has a velocity to clear") {
            check(true);
        }
    }

    TEST_CASE("regression - #428 pulling a completed step cannot move a switched off object") {
        const auto check = [](bool character) {
            core::jobs::job_system jobs = {};
            physics_fixture fixture(jobs);
            drawn_poses view(fixture);
            const ecs::entity object = view.create_at(math::vec3(0.0f));
            const ecs::entity target = switch_for(view, object);
            if (!character) {
                add_moving_box(fixture.world, object);
            } else {
                physics::character_controller controller = {};
                controller.velocity.x = 3.0f;
                controller.flags = physics::character_flags::NONE;
                CONJURE_REQUIRE_OK(fixture.world.add<physics::character_controller>(object, controller));
            }
            fixture.physics.push_transforms(STEP);
            fixture.physics.step(STEP);
            CHECK(fixture.position_of(object).x > 0.0f);
            CONJURE_REQUIRE_OK(view.scene.set_enabled(target, false));
            fixture.physics.pull_transforms();
            CHECK(fixture.transform_position(object) == math::vec3(0.0f));
            fixture.run_steps(2);
            CHECK(fixture.physics.body_count() == 0);
            CHECK(fixture.physics.stats().characters == 0);
            CHECK(hit_at(fixture, 0.0f).is_null());
            CHECK_FALSE(fixture.world.has<scene::interpolated_transform>(object));
            view.move_to(object, math::vec3(5.0f, 0.0f, 0.0f));
            CONJURE_REQUIRE_OK(view.scene.set_enabled(target, true));
            fixture.run_step();
            CHECK(fixture.position_of(object).x == doctest::Approx(5.0f + 3.0f * STEP));
            CHECK(view.draw(object).x == doctest::Approx(fixture.position_of(object).x));
        };
        SUBCASE("rigid body") {
            check(false);
        }
        SUBCASE("character") {
            check(true);
        }
    }

    TEST_CASE("regression - #428 turning on before the next push cannot replay a skipped pull") {
        const auto check = [](bool character) {
            core::jobs::job_system jobs = {};
            physics_fixture fixture(jobs);
            drawn_poses view(fixture);
            const ecs::entity object = view.create_at(math::vec3(0.0f));
            const ecs::entity target = switch_for(view, object);
            if (character) {
                physics::character_controller controller = {};
                controller.flags = physics::character_flags::NONE;
                controller.velocity.x = 3.0f;
                CONJURE_REQUIRE_OK(fixture.world.add<physics::character_controller>(object, controller));
            } else {
                add_moving_box(fixture.world, object);
            }
            fixture.run_steps(2);
            const f32 start = fixture.transform_position(object).x;
            REQUIRE(start == doctest::Approx(6.0f * STEP));
            if (!character) {
                // An impulse that never reached the component must not change the stored velocity.
                CONJURE_REQUIRE_OK(fixture.physics.add_impulse(object, math::vec3(1.0f, 0.0f, 0.0f)));
            }
            fixture.physics.push_transforms(STEP);
            fixture.physics.step(STEP);
            REQUIRE(fixture.position_of(object).x > start);
            CONJURE_REQUIRE_OK(view.scene.set_enabled(target, false));
            fixture.physics.pull_transforms();
            fixture.physics.collect_contact_events();
            REQUIRE(fixture.transform_position(object).x == start);
            CONJURE_REQUIRE_OK(view.scene.set_enabled(target, true));
            fixture.physics.push_transforms(STEP);
            CHECK(fixture.physics.body_count() == 1);
            CHECK(fixture.position_of(object).x == doctest::Approx(start));
            CHECK(view.draw(object).x == doctest::Approx(start));
            fixture.physics.step(STEP);
            fixture.physics.pull_transforms();
            CHECK(fixture.transform_position(object).x == doctest::Approx(start + 3.0f * STEP));
            CHECK(view.draw(object).x == doctest::Approx(start + 3.0f * STEP));
        };
        SUBCASE("rigid body") {
            check(false);
        }
        SUBCASE("character") {
            check(true);
        }
    }

    TEST_CASE("regression - #428 a one-step platform move expires across a switch but later velocities survive") {
        const auto check = [](bool keepLinear, bool keepAngular, bool release) {
            core::jobs::job_system jobs = {};
            physics_fixture fixture(jobs);
            drawn_poses view(fixture);
            const ecs::entity plate = view.create_at(math::vec3(0.0f));
            const ecs::entity toggle = switch_for(view, plate);
            physics::rigid_body body = {};
            body.motionType = physics::motion_type::KINEMATIC;
            body.gravityFactor = 0.0f;
            body.linearDamping = 0.0f;
            body.angularDamping = 0.0f;
            CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(plate, body));
            CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(plate));
            fixture.run_step();
            math::transform target = {};
            target.position.y = 0.1f;
            target.rotation = glm::angleAxis(0.1f, math::vec3(0.0f, 1.0f, 0.0f));
            CONJURE_REQUIRE_OK(fixture.physics.move_kinematic(plate, target));
            const math::vec3 linear = math::vec3(1.0f, 0.0f, 0.0f);
            const math::vec3 angular = math::vec3(2.0f, 0.0f, 0.0f);
            if (keepLinear) {
                CONJURE_REQUIRE_OK(fixture.physics.set_linear_velocity(plate, linear));
            }
            fixture.run_step();
            const auto moved = fixture.physics.body_pose(plate);
            REQUIRE(moved.has_value());
            if (!keepLinear) {
                REQUIRE(moved->position.y == doctest::Approx(target.position.y));
            }
            CONJURE_REQUIRE_OK(view.scene.set_enabled(toggle, false));
            if (release) {
                CONJURE_REQUIRE_NOT_NULL(fixture.world.get<physics::rigid_body>(plate)).motionType =
                  physics::motion_type::DYNAMIC;
            }
            fixture.run_step();
            REQUIRE_FALSE(fixture.physics.has_body(plate));
            if (keepAngular) {
                CONJURE_REQUIRE_NOT_NULL(fixture.world.get<physics::rigid_body>(plate)).angularVelocity = angular;
            }
            CONJURE_REQUIRE_OK(view.scene.set_enabled(toggle, true));
            fixture.run_steps(4);
            const auto &pulled = CONJURE_REQUIRE_NOT_NULL(fixture.world.get<physics::rigid_body>(plate));
            if (release) {
                CHECK(pulled.linearVelocity.y == doctest::Approx(target.position.y / STEP));
                CHECK(pulled.angularVelocity.y > 0.0f);
                CHECK(fixture.position_of(plate).y == doctest::Approx(5.0f * target.position.y));
                return;
            }
            const math::vec3 expectedLinear = keepLinear ? linear : math::vec3(0.0f);
            const math::vec3 expectedAngular = keepAngular ? angular : math::vec3(0.0f);
            CHECK(glm::length(pulled.linearVelocity - expectedLinear) < 1.0e-4f);
            CHECK(glm::length(pulled.angularVelocity - expectedAngular) < 1.0e-4f);
            const auto pose = fixture.physics.body_pose(plate);
            REQUIRE(pose.has_value());
            CHECK(glm::length(pose->position - moved->position - expectedLinear * (4.0f * STEP)) < 1.0e-4f);
            if (!keepAngular) {
                CHECK(std::abs(glm::dot(pose->rotation, target.rotation)) > 0.99999f);
            }
        };
        SUBCASE("the move ends at the target") {
            check(false, false, false);
        }
        SUBCASE("a queued linear velocity overrides just the climb") {
            check(true, false, false);
        }
        SUBCASE("an angular velocity written while off overrides just the turn") {
            check(false, true, false);
        }
        SUBCASE("a platform made dynamic keeps both parts of the move") {
            check(false, false, true);
        }
    }

    TEST_CASE("regression - #428 a skipped platform pull preserves stored speed but never replays an expired move") {
        const auto check = [](bool skipStop) {
            core::jobs::job_system jobs = {};
            physics_fixture fixture(jobs);
            drawn_poses view(fixture);
            const ecs::entity plate = view.create_at(math::vec3(0.0f));
            const ecs::entity toggle = switch_for(view, plate);
            physics::rigid_body body = {};
            body.motionType = physics::motion_type::KINEMATIC;
            body.linearVelocity.x = 1.0f;
            CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(plate, body));
            CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(plate));
            fixture.run_step();
            math::transform target = {};
            target.position.y = 0.1f;
            CONJURE_REQUIRE_OK(fixture.physics.move_kinematic(plate, target));
            math::vec3 expected = body.linearVelocity;
            if (skipStop) {
                fixture.run_step();
                expected = math::vec3(0.0f);
            }
            const math::vec3 start = fixture.transform_position(plate);
            fixture.physics.push_transforms(STEP);
            fixture.physics.step(STEP);
            CONJURE_REQUIRE_OK(view.scene.set_enabled(toggle, false));
            fixture.physics.pull_transforms();
            fixture.physics.collect_contact_events();
            CONJURE_REQUIRE_OK(view.scene.set_enabled(toggle, true));
            fixture.run_steps(3);
            const auto &pulled = CONJURE_REQUIRE_NOT_NULL(fixture.world.get<physics::rigid_body>(plate));
            CHECK(glm::length(pulled.linearVelocity - expected) < 1.0e-4f);
            CHECK(glm::length(fixture.position_of(plate) - start - expected * (3.0f * STEP)) < 1.0e-4f);
        };
        SUBCASE("skip the pull of the move itself") {
            check(false);
        }
        SUBCASE("skip the pull that publishes its stop") {
            check(true);
        }
    }

    TEST_CASE("regression - #428 a speed edited before a missed stop survives an immediate switch") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        drawn_poses view(fixture);
        const ecs::entity plate = view.create_at(math::vec3(0.0f));
        const ecs::entity toggle = switch_for(view, plate);
        physics::rigid_body body = {};
        body.motionType = physics::motion_type::KINEMATIC;
        CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(plate, body));
        CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(plate));
        fixture.run_step();
        math::transform target = {};
        target.position.y = 0.1f;
        CONJURE_REQUIRE_OK(fixture.physics.move_kinematic(plate, target));
        fixture.run_step();
        auto &edited = CONJURE_REQUIRE_NOT_NULL(fixture.world.get<physics::rigid_body>(plate));
        edited.linearVelocity.x = 2.0f;
        edited.angularVelocity.z = 1.0f;
        const math::vec3 linear = edited.linearVelocity;
        const math::vec3 angular = edited.angularVelocity;
        fixture.physics.push_transforms(STEP);
        fixture.physics.step(STEP);
        CONJURE_REQUIRE_OK(view.scene.set_enabled(toggle, false));
        fixture.physics.pull_transforms();
        fixture.physics.collect_contact_events();
        CONJURE_REQUIRE_OK(view.scene.set_enabled(toggle, true));
        fixture.run_step();
        const auto &pulled = CONJURE_REQUIRE_NOT_NULL(fixture.world.get<physics::rigid_body>(plate));
        CHECK(glm::length(pulled.linearVelocity - linear) < 1.0e-4f);
        CHECK(glm::length(pulled.angularVelocity - angular) < 1.0e-4f);
    }

    TEST_CASE("regression - #428 a native command before a missed stop cannot revive a platform move") {
        const auto check = [](bool teleport, bool editLinear, bool editAngular) {
            core::jobs::job_system jobs = {};
            physics_fixture fixture(jobs);
            drawn_poses view(fixture);
            const ecs::entity plate = view.create_at(math::vec3(0.0f));
            const ecs::entity toggle = switch_for(view, plate);
            physics::rigid_body body = {};
            body.motionType = physics::motion_type::KINEMATIC;
            CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(plate, body));
            CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(plate));
            fixture.run_step();
            math::transform target = {};
            target.position.y = 0.1f;
            target.rotation = glm::angleAxis(0.1f, math::vec3(0.0f, 1.0f, 0.0f));
            CONJURE_REQUIRE_OK(fixture.physics.move_kinematic(plate, target));
            fixture.run_step();
            const math::vec3 start = fixture.transform_position(plate);
            const math::vec3 linear(2.0f, 0.0f, 0.0f);
            const math::vec3 angular(0.0f, 0.0f, 1.0f);
            if (teleport) {
                target.position.x = 4.0f;
                CONJURE_REQUIRE_OK(fixture.physics.teleport(plate, target));
            } else {
                CONJURE_REQUIRE_OK(fixture.physics.set_linear_velocity(plate, linear));
                CONJURE_REQUIRE_OK(fixture.physics.set_angular_velocity(plate, angular));
            }
            fixture.physics.push_transforms(STEP);
            fixture.physics.step(STEP);
            REQUIRE(fixture.position_of(plate).x == doctest::Approx(teleport ? target.position.x : linear.x * STEP));
            // Commands have reached Jolt, but the component still shows the move. An edit made now,
            // even to the same speed as a command, is the only part the platform should keep.
            auto &shown = CONJURE_REQUIRE_NOT_NULL(fixture.world.get<physics::rigid_body>(plate));
            REQUIRE(shown.linearVelocity.y > 0.0f);
            REQUIRE(shown.angularVelocity.y > 0.0f);
            if (editLinear) {
                shown.linearVelocity = linear;
            }
            if (editAngular) {
                shown.angularVelocity = angular;
            }
            CONJURE_REQUIRE_OK(view.scene.set_enabled(toggle, false));
            fixture.physics.pull_transforms();
            fixture.physics.collect_contact_events();
            CONJURE_REQUIRE_OK(view.scene.set_enabled(toggle, true));
            fixture.run_steps(3);
            const auto &pulled = CONJURE_REQUIRE_NOT_NULL(fixture.world.get<physics::rigid_body>(plate));
            const math::vec3 expectedLinear = editLinear ? linear : math::vec3(0.0f);
            const math::vec3 expectedAngular = editAngular ? angular : math::vec3(0.0f);
            CHECK(glm::length(pulled.linearVelocity - expectedLinear) < 1.0e-4f);
            CHECK(glm::length(pulled.angularVelocity - expectedAngular) < 1.0e-4f);
            CHECK(glm::length(fixture.position_of(plate) - start - expectedLinear * (3.0f * STEP)) < 1.0e-4f);
        };
        SUBCASE("teleport clears the body's motion before the pull") {
            check(true, false, false);
        }
        SUBCASE("native velocities change the body alone") {
            check(false, false, false);
        }
        SUBCASE("a linear edit survives without carrying the old spin") {
            check(false, true, false);
        }
        SUBCASE("an angular edit survives without carrying the old climb") {
            check(false, false, true);
        }
    }

    TEST_CASE("regression - #428 START_ASLEEP does not stop a moving body when it comes back") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        drawn_poses view(fixture);
        const ecs::entity box = view.create_at(math::vec3(0.0f));
        const ecs::entity target = switch_for(view, box);
        physics::rigid_body body = {};
        body.flags |= physics::rigid_body_flags::START_ASLEEP;
        body.gravityFactor = 0.0f;
        body.linearDamping = 0.0f;
        CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(box, body));
        CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(box));
        fixture.run_step();
        REQUIRE(fixture.physics.is_sleeping(box));
        CONJURE_REQUIRE_OK(fixture.physics.wake(box));
        CONJURE_REQUIRE_OK(fixture.physics.set_linear_velocity(box, math::vec3(3.0f, 0.0f, 0.0f)));
        fixture.run_step();
        REQUIRE(fixture.position_of(box).x == doctest::Approx(3.0f * STEP));
        CONJURE_REQUIRE_OK(view.scene.set_enabled(target, false));
        fixture.run_step();
        REQUIRE_FALSE(fixture.physics.has_body(box));
        CONJURE_REQUIRE_OK(view.scene.set_enabled(target, true));
        fixture.run_step();
        CHECK_FALSE(fixture.physics.is_sleeping(box));
        CHECK(fixture.position_of(box).x == doctest::Approx(6.0f * STEP));
    }

    TEST_CASE("regression - #428 a velocity written while off wakes a body that started asleep") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        drawn_poses view(fixture);
        const ecs::entity box = view.create_at(math::vec3(0.0f));
        const ecs::entity toggle = switch_for(view, box);
        physics::rigid_body body = {};
        body.flags |= physics::rigid_body_flags::START_ASLEEP;
        body.gravityFactor = 0.0f;
        body.linearDamping = 0.0f;
        CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(box, body));
        CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(box));
        fixture.run_step();
        REQUIRE(fixture.physics.is_sleeping(box));
        CONJURE_REQUIRE_OK(view.scene.set_enabled(toggle, false));
        fixture.run_step();
        REQUIRE_FALSE(fixture.physics.has_body(box));
        CONJURE_REQUIRE_NOT_NULL(fixture.world.get<physics::rigid_body>(box)).linearVelocity.x = 3.0f;
        CONJURE_REQUIRE_OK(view.scene.set_enabled(toggle, true));
        fixture.run_step();
        CHECK_FALSE(fixture.physics.is_sleeping(box));
        CHECK(fixture.position_of(box).x == doctest::Approx(3.0f * STEP));
    }

    TEST_CASE("regression - #428 a replacement body does not inherit the old body's wake state") {
        enum class timing : u8 {
            BEFORE_PUSH,
            AFTER_PUSH,
            MISSED_PULL,
            IMMEDIATE_RETURN
        };
        const auto check = [](timing when) {
            core::jobs::job_system jobs = {};
            physics_fixture fixture(jobs);
            drawn_poses view(fixture);
            const ecs::entity box = view.create_at(math::vec3(0.0f));
            const ecs::entity toggle = switch_for(view, box);
            physics::rigid_body body = {};
            body.flags |= physics::rigid_body_flags::START_ASLEEP;
            CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(box, body));
            CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(box));
            fixture.run_step();
            REQUIRE(fixture.physics.is_sleeping(box));
            CONJURE_REQUIRE_OK(fixture.physics.wake(box));
            fixture.run_step();
            REQUIRE_FALSE(fixture.physics.is_sleeping(box));
            const math::vec3 start = fixture.transform_position(box);
            const bool skipPull = when == timing::MISSED_PULL;
            if (skipPull) {
                fixture.physics.push_transforms(STEP);
                fixture.physics.step(STEP);
            }
            CONJURE_REQUIRE_OK(view.scene.set_enabled(toggle, false));
            if (skipPull) {
                fixture.physics.pull_transforms();
                fixture.physics.collect_contact_events();
            } else if (when == timing::AFTER_PUSH) {
                fixture.run_step();
                REQUIRE_FALSE(fixture.physics.has_body(box));
            }
            // Keep the collider. The replacement must start with its own sleep state.
            CONJURE_REQUIRE_OK(fixture.world.remove<physics::rigid_body>(box));
            CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(box, body));
            if (when == timing::BEFORE_PUSH) {
                fixture.run_step();
                REQUIRE_FALSE(fixture.physics.has_body(box));
            }
            CONJURE_REQUIRE_OK(view.scene.set_enabled(toggle, true));
            fixture.run_steps(3);
            REQUIRE(fixture.physics.has_body(box));
            CHECK(fixture.physics.is_sleeping(box));
            CHECK(fixture.position_of(box) == start);
            CHECK(fixture.transform_position(box) == start);
        };
        SUBCASE("replace before the off push") {
            check(timing::BEFORE_PUSH);
        }
        SUBCASE("replace after the off push") {
            check(timing::AFTER_PUSH);
        }
        SUBCASE("replace after a missed pull and re-enable before the next push") {
            check(timing::MISSED_PULL);
        }
        SUBCASE("replace while off and re-enable without a push or pull") {
            check(timing::IMMEDIATE_RETURN);
        }
    }

    TEST_CASE("regression - #428 a body replaced just before switching off starts with its own motion") {
        const auto check = [](bool platform) {
            core::jobs::job_system jobs = {};
            physics_fixture fixture(jobs);
            drawn_poses view(fixture);
            const ecs::entity box = view.create_at(math::vec3(0.0f));
            const ecs::entity toggle = switch_for(view, box);
            physics::rigid_body fresh = {};
            if (platform) {
                fresh.motionType = physics::motion_type::KINEMATIC;
            } else {
                fresh.flags |= physics::rigid_body_flags::START_ASLEEP;
            }
            CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(box, fresh));
            CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(box));
            fixture.run_step();
            if (platform) {
                math::transform target = {};
                target.position.y = 0.1f;
                target.rotation = glm::angleAxis(0.1f, math::vec3(0.0f, 1.0f, 0.0f));
                CONJURE_REQUIRE_OK(fixture.physics.move_kinematic(box, target));
                fixture.run_step();
                fresh = CONJURE_REQUIRE_NOT_NULL(fixture.world.get<physics::rigid_body>(box));
                REQUIRE(fresh.linearVelocity.y > 0.0f);
                REQUIRE(fresh.angularVelocity.y > 0.0f);
            } else {
                REQUIRE(fixture.physics.is_sleeping(box));
                CONJURE_REQUIRE_OK(fixture.physics.wake(box));
                fixture.run_step();
                REQUIRE_FALSE(fixture.physics.is_sleeping(box));
            }
            const math::vec3 start = fixture.transform_position(box);
            // The collider keeps the old row until the next push. The switch comes first.
            CONJURE_REQUIRE_OK(fixture.world.remove<physics::rigid_body>(box));
            CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(box, fresh));
            REQUIRE(fixture.physics.has_body(box));
            CONJURE_REQUIRE_OK(view.scene.set_enabled(toggle, false));
            REQUIRE_FALSE(fixture.physics.has_body(box));
            CONJURE_REQUIRE_OK(view.scene.set_enabled(toggle, true));
            fixture.run_steps(2);
            REQUIRE(fixture.physics.has_body(box));
            if (platform) {
                const auto &pulled = CONJURE_REQUIRE_NOT_NULL(fixture.world.get<physics::rigid_body>(box));
                CHECK(pulled.linearVelocity.y == doctest::Approx(fresh.linearVelocity.y));
                CHECK(pulled.angularVelocity.y == doctest::Approx(fresh.angularVelocity.y));
                CHECK(fixture.position_of(box).y == doctest::Approx(start.y + 2.0f * STEP * fresh.linearVelocity.y));
            } else {
                CHECK(fixture.physics.is_sleeping(box));
                CHECK(fixture.position_of(box) == start);
            }
        };
        SUBCASE("a new sleeping body replaces an awake one") {
            check(false);
        }
        SUBCASE("a fresh platform has exactly the previous move's velocities") {
            check(true);
        }
    }

    TEST_CASE("regression - #428 a fresh platform can keep the exact speed of an old one-step move") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        drawn_poses view(fixture);
        const ecs::entity plate = view.create_at(math::vec3(0.0f));
        const ecs::entity toggle = switch_for(view, plate);
        physics::rigid_body body = {};
        body.motionType = physics::motion_type::KINEMATIC;
        CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(plate, body));
        CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(plate));
        fixture.run_step();
        math::transform target = {};
        target.position.y = 0.1f;
        target.rotation = glm::angleAxis(0.1f, math::vec3(0.0f, 1.0f, 0.0f));
        CONJURE_REQUIRE_OK(fixture.physics.move_kinematic(plate, target));
        fixture.run_step();
        body = CONJURE_REQUIRE_NOT_NULL(fixture.world.get<physics::rigid_body>(plate));
        REQUIRE(body.linearVelocity.y > 0.0f);
        REQUIRE(body.angularVelocity.y > 0.0f);
        CONJURE_REQUIRE_OK(view.scene.set_enabled(toggle, false));
        CONJURE_REQUIRE_OK(fixture.world.remove<physics::rigid_body>(plate));
        CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(plate, body));
        fixture.run_step();
        REQUIRE_FALSE(fixture.physics.has_body(plate));
        CONJURE_REQUIRE_OK(view.scene.set_enabled(toggle, true));
        fixture.run_steps(2);
        const auto &pulled = CONJURE_REQUIRE_NOT_NULL(fixture.world.get<physics::rigid_body>(plate));
        CHECK(pulled.linearVelocity.y == doctest::Approx(body.linearVelocity.y));
        CHECK(pulled.angularVelocity.y == doctest::Approx(body.angularVelocity.y));
        CHECK(fixture.position_of(plate).y == doctest::Approx(3.0f * target.position.y));
    }

    TEST_CASE("regression - #428 an old step cannot write into a body replaced while off before pull") {
        enum class old_motion : u8 {
            ONE_STEP,
            CARRIED,
            FROZEN
        };
        const auto check = [](old_motion motion) {
            core::jobs::job_system jobs = {};
            physics_fixture fixture(jobs);
            drawn_poses view(fixture);
            const ecs::entity plate = view.create_at(math::vec3(0.0f));
            const ecs::entity toggle = switch_for(view, plate);
            physics::rigid_body original = {};
            original.motionType = physics::motion_type::KINEMATIC;
            if (motion == old_motion::CARRIED) {
                original.flags |= physics::rigid_body_flags::KINEMATIC_MOVES_WITH_TRANSFORM;
            } else if (motion == old_motion::FROZEN) {
                original.motionType = physics::motion_type::STATIC;
            }
            CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(plate, original));
            CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(plate));
            fixture.run_step();
            math::transform target = {};
            target.position.y = 0.1f;
            if (motion == old_motion::ONE_STEP) {
                target.rotation = glm::angleAxis(0.1f, math::vec3(0.0f, 1.0f, 0.0f));
                CONJURE_REQUIRE_OK(fixture.physics.move_kinematic(plate, target));
            } else if (motion == old_motion::CARRIED) {
                view.move_to(plate, target.position);
            } else {
                // The old static body owes a zero to its component at the pull.
                CONJURE_REQUIRE_NOT_NULL(fixture.world.get<physics::rigid_body>(plate)).linearVelocity.x = 2.0f;
            }
            fixture.physics.push_transforms(STEP);
            fixture.physics.step(STEP);
            if (motion != old_motion::FROZEN) {
                REQUIRE(fixture.position_of(plate).y == doctest::Approx(target.position.y));
            }
            const math::vec3 start = fixture.transform_position(plate);
            CONJURE_REQUIRE_OK(view.scene.set_enabled(toggle, false));
            CONJURE_REQUIRE_OK(fixture.world.remove<physics::rigid_body>(plate));
            physics::rigid_body fresh = {};
            fresh.motionType = physics::motion_type::KINEMATIC;
            if (motion == old_motion::FROZEN) {
                fresh.linearVelocity.x = 3.0f;
                fresh.angularVelocity.y = 1.0f;
            }
            CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(plate, fresh));
            CONJURE_REQUIRE_OK(view.scene.set_enabled(toggle, true));
            fixture.physics.pull_transforms();
            fixture.physics.collect_contact_events();
            const auto &pulled = CONJURE_REQUIRE_NOT_NULL(fixture.world.get<physics::rigid_body>(plate));
            CHECK(pulled.linearVelocity == fresh.linearVelocity);
            CHECK(pulled.angularVelocity == fresh.angularVelocity);
            CHECK(fixture.transform_position(plate) == start);
            fixture.run_steps(3);
            CHECK(glm::length(fixture.position_of(plate) - start - fresh.linearVelocity * (3.0f * STEP)) < 1.0e-4f);
        };
        SUBCASE("the one-step move belongs to the old platform") {
            check(old_motion::ONE_STEP);
        }
        SUBCASE("the old transform's speed must not carry over") {
            check(old_motion::CARRIED);
        }
        SUBCASE("the old static body's stop must not clear the new speed") {
            check(old_motion::FROZEN);
        }
    }

    TEST_CASE("regression - #428 a loaded disabled hierarchy has no bodies before or after attach") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        drawn_poses view(fixture);
        const ecs::entity parent = view.create_at(math::vec3(0.0f));
        const ecs::entity child = view.create_at(math::vec3(4.0f, 0.0f, 0.0f));
        CONJURE_REQUIRE_OK(view.scene.set_parent(child, parent));
        CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(parent));
        add_moving_box(fixture.world, child);
        CONJURE_REQUIRE_OK(view.scene.set_enabled(parent, false));
        core::json::writer out = {};
        CONJURE_REQUIRE_OK(scene::scene_serializer::save_scene(view.scene, out));
        const auto parsed = core::json::document::parse(out.finish());
        CONJURE_REQUIRE_OK(parsed);
        const auto document = scene::scene_serializer::parse_document(parsed.value().root(), fixture.registry);
        CONJURE_REQUIRE_OK(document);
        view.scene.clear();
        SUBCASE("physics attached during load") {}
        SUBCASE("physics attached after load") {
            fixture.physics.detach();
        }
        CONJURE_REQUIRE_OK(scene::scene_serializer::load_scene(
          view.scene,
          document.value(),
          scene::SCENE_ID_AUTHORED,
          scene::guid_policy::KEEP
        ));
        if (!fixture.physics.is_attached()) {
            CONJURE_REQUIRE_OK(fixture.physics.attach(fixture.world));
        }
        fixture.run_step();
        CHECK(fixture.physics.body_count() == 0);
        CHECK(fixture.physics.stats().bodiesWithoutShape == 0);
        CHECK(hit_at(fixture, 0.0f).is_null());
        CHECK(hit_at(fixture, 4.0f).is_null());
        REQUIRE(view.scene.roots().size() == 1);
        CONJURE_REQUIRE_OK(view.scene.set_enabled(view.scene.roots().front().entity, true));
        fixture.run_step();
        CHECK(fixture.physics.body_count() == 2);
        CHECK_FALSE(hit_at(fixture, 0.0f).is_null());
        CHECK_FALSE(hit_at(fixture, 4.0f).is_null());
    }

    TEST_CASE("regression - #428 repeating switches preserves the order of poses and contact events") {
        const auto run = []() {
            core::jobs::job_system jobs = {};
            physics_fixture fixture(jobs);
            drawn_poses view(fixture);
            const ecs::entity parent = view.create_at(math::vec3(0.0f));
            const ecs::entity child = view.create_at(math::vec3(2.0f, 0.0f, 0.0f));
            CONJURE_REQUIRE_OK(view.scene.set_parent(child, parent));
            add_moving_box(fixture.world, parent);
            add_moving_box(fixture.world, child);
            const ecs::entity sensor = view.create_at(math::vec3(0.0f));
            physics::box_collider volume = {};
            volume.halfExtents = math::vec3(8.0f);
            volume.isTrigger = true;
            CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(sensor, volume));
            std::vector<step_record> records = {};
            for (u32 step = 0; step < 32; ++step) {
                CAPTURE(step);
                const bool enabled = step % 4 != 2;
                CONJURE_REQUIRE_OK(view.scene.set_enabled(parent, enabled));
                fixture.run_step();
                CHECK(fixture.physics.body_count() == (enabled ? 3u : 1u));
                step_record &record = records.emplace_back();
                if (enabled) {
                    for (const auto object : {parent, child}) {
                        const auto pose = fixture.physics.body_pose(object);
                        REQUIRE(pose.has_value());
                        record.poses.push_back(*pose);
                    }
                }
                const auto events = fixture.physics.contact_events();
                record.events.assign(events.begin(), events.end());
            }
            return records;
        };
        const auto first = run();
        const auto second = run();
        CHECK(first == second);
    }

    TEST_CASE("regression - #428 an always enabled scene repeats every pose and contact bit for bit") {
        // Record the same scenario with and without the change. The digest lets the two builds be compared
        // on one host without making another compiler or physics backend match this one's float results.
        core::jobs::job_system jobs = {};
        const determinism_setup setup = {.boxes = 20, .steps = 80};
        const std::vector<step_record> first = run_determinism_scenario(jobs, setup);
        const std::vector<step_record> second = run_determinism_scenario(jobs, setup);
        REQUIRE(first.size() == second.size());
        u64 digest = core::hash::FNV1A64_OFFSET_BASIS;
        usize events = 0;
        for (usize index = 0; index < first.size(); ++index) {
            CAPTURE(index);
            CHECK(first[index] == second[index]);
            digest = core::hash::fnv1a64(std::as_bytes(std::span(first[index].poses)), digest);
            digest = core::hash::fnv1a64(std::as_bytes(std::span(first[index].events)), digest);
            events += first[index].events.size();
        }
        CHECK(events > 0);
        MESSAGE("Always enabled poses and contacts = " << digest);
    }
}
