#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/doctest.h"
#include "physics_test_fixture.h"

#include "conjure/core/math/transform.h"
#include "conjure/core/string_id.h"
#include "conjure/physics/components.h"
#include "conjure/scene/components.h"

#include <array>
#include <initializer_list>
#include <string_view>
#include <vector>

using namespace conjure;
using namespace physics_test;

// A body that has come to rest goes to sleep, and Jolt wakes a sleeping body only through a contact with an
// awake one. When what it rests on is taken away, moved, resized, made a trigger or put on another layer no
// such contact follows, so physics_world wakes the sleepers itself (#348). A body can also be calm and awake:
// what it rests on may not sleep (a lift, a neighbour that moves), or it has not been calm for quite long
// enough. Its sleep timer has run out or nearly, so it falls asleep in the first step in which it is alone, a
// few millimetres under where it stood, and it has to be woken the same way. Every case here runs with the
// default sleeping settings: with sleeping off none of this can be seen.

namespace {

    /// <summary>
    /// What the sleeping box rests on.
    /// </summary>
    enum class support_kind : u8 {
        STATIC_BODY,
        KINEMATIC_BODY,
        COLLIDERS_ONLY,
        DYNAMIC_BODY,
    };

    /// <summary>
    /// What happens to the support.
    /// </summary>
    enum class support_edit : u8 {
        DESTROY,
        REMOVE_COLLIDER,
        TELEPORT,
        MOVE_TRANSFORM,
        SHRINK,
        SCALE_DOWN,
        MAKE_TRIGGER,
        CHANGE_LAYER,
    };

    inline constexpr std::array<support_kind, 4> SUPPORT_KINDS = {
      support_kind::STATIC_BODY,
      support_kind::KINEMATIC_BODY,
      support_kind::COLLIDERS_ONLY,
      support_kind::DYNAMIC_BODY,
    };

    inline constexpr std::array<support_edit, 8> SUPPORT_EDITS = {
      support_edit::DESTROY,
      support_edit::REMOVE_COLLIDER,
      support_edit::TELEPORT,
      support_edit::MOVE_TRANSFORM,
      support_edit::SHRINK,
      support_edit::SCALE_DOWN,
      support_edit::MAKE_TRIGGER,
      support_edit::CHANGE_LAYER,
    };

    [[nodiscard]] std::string_view name_of(support_kind kind) noexcept {
        switch (kind) {
            case support_kind::STATIC_BODY:
                return "a static body";
            case support_kind::KINEMATIC_BODY:
                return "a kinematic body";
            case support_kind::COLLIDERS_ONLY:
                return "colliders without a rigid_body";
            case support_kind::DYNAMIC_BODY:
                return "a dynamic body";
        }
        return "?";
    }

    [[nodiscard]] std::string_view name_of(support_edit edit) noexcept {
        switch (edit) {
            case support_edit::DESTROY:
                return "its entity is destroyed";
            case support_edit::REMOVE_COLLIDER:
                return "its collider is removed";
            case support_edit::TELEPORT:
                return "it is teleported away";
            case support_edit::MOVE_TRANSFORM:
                return "its local_transform is moved away";
            case support_edit::SHRINK:
                return "its collider shrinks";
            case support_edit::SCALE_DOWN:
                return "its scale shrinks";
            case support_edit::MAKE_TRIGGER:
                return "its collider becomes a trigger";
            case support_edit::CHANGE_LAYER:
                return "it moves to a layer the box does not collide with";
        }
        return "?";
    }

    /// <summary>
    /// A layer is a field of rigid_body, so colliders on their own cannot change theirs.
    /// </summary>
    [[nodiscard]] bool applies(support_kind kind, support_edit edit) noexcept {
        return !(kind == support_kind::COLLIDERS_ONLY && edit == support_edit::CHANGE_LAYER);
    }

    /// <summary>
    /// Settings with a second layer, "apart", that does not collide with the default layer.
    /// </summary>
    [[nodiscard]] physics::physics_settings settings_with_apart_layer() {
        physics::physics_settings settings = test_settings();
        REQUIRE(settings.layers.add_layer(core::string_id("apart")).has_value());
        settings.layers.set_collides(0, 1, false);
        return settings;
    }

    inline constexpr u8 APART_LAYER = 1;

    /// <summary>
    /// Settings with a second layer, "ghost", that collides with nothing, itself included.
    /// </summary>
    [[nodiscard]] physics::physics_settings settings_with_ghost_layer() {
        physics::physics_settings settings = test_settings();
        REQUIRE(settings.layers.add_layer(core::string_id("ghost")).has_value());
        settings.layers.set_collides(0, 1, false);
        settings.layers.set_collides(1, 1, false);
        return settings;
    }

    inline constexpr u8 GHOST_LAYER = 1;

    /// <summary>
    /// A support and the box that sleeps on it.
    /// </summary>
    struct resting_scene {
        ecs::entity support = {};
        ecs::entity sleeper = {};
        f32 restHeight = 0.0f;
    };

    /// <summary>
    /// Steps until the body sleeps (REQUIREs that it does within ten seconds).
    /// </summary>
    void run_until_asleep(physics_fixture &fixture, ecs::entity body) {
        for (u32 step = 0; step < 600 && !fixture.settled(body); ++step) {
            fixture.run_step();
        }
        REQUIRE(fixture.settled(body));
    }

    /// <summary>
    /// A slab of 4 x 0.5 x 4 m whose top face is y = 2, with nothing beneath it.
    /// </summary>
    [[nodiscard]] ecs::entity spawn_slab(physics_fixture &fixture, support_kind kind) {
        const math::vec3 centre = math::vec3(0.0f, 1.75f, 0.0f);
        const math::vec3 halfExtents = math::vec3(2.0f, 0.25f, 2.0f);
        if (kind == support_kind::COLLIDERS_ONLY) {
            const ecs::entity slab = fixture.create_at(centre);
            physics::box_collider collider = {};
            collider.halfExtents = halfExtents;
            CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(slab, collider));
            return slab;
        }
        const physics::motion_type motion =
          kind == support_kind::STATIC_BODY ? physics::motion_type::STATIC : physics::motion_type::KINEMATIC;
        return fixture.spawn_box(centre, motion, halfExtents);
    }

    /// <summary>
    /// The box asleep on its support. On a slab it rests off the centre, at x = 1.2, so that a slab which
    /// shrinks about its centre no longer reaches under it. The dynamic support is a crate on the ground
    /// with the box on top: a stack of two.
    /// </summary>
    [[nodiscard]] resting_scene build_resting_scene(physics_fixture &fixture, support_kind kind) {
        resting_scene scene = {};
        if (kind == support_kind::DYNAMIC_BODY) {
            (void)fixture.spawn_ground();
            scene.support = fixture.spawn_box(math::vec3(0.0f, 0.5f, 0.0f));
            scene.sleeper = fixture.spawn_box(math::vec3(0.0f, 1.5f, 0.0f));
            scene.restHeight = 1.5f;
        } else {
            scene.support = spawn_slab(fixture, kind);
            scene.sleeper = fixture.spawn_box(math::vec3(1.2f, 2.5f, 0.0f));
            scene.restHeight = 2.5f;
        }
        run_until_asleep(fixture, scene.sleeper);
        if (kind == support_kind::DYNAMIC_BODY || kind == support_kind::KINEMATIC_BODY) {
            run_until_asleep(fixture, scene.support);
        }
        REQUIRE(fixture.position_of(scene.sleeper).y == doctest::Approx(scene.restHeight).epsilon(0.02));
        return scene;
    }

    /// <summary>
    /// How a kinematic plate is moved: through its local_transform (KINEMATIC_MOVES_WITH_TRANSFORM) or with
    /// physics_world::move_kinematic.
    /// </summary>
    enum class plate_drive : u8 {
        TRANSFORM,
        MOVE_COMMAND,
    };

    inline constexpr std::array<plate_drive, 2> PLATE_DRIVES = {plate_drive::TRANSFORM, plate_drive::MOVE_COMMAND};

    [[nodiscard]] std::string_view name_of(plate_drive drive) noexcept {
        return drive == plate_drive::TRANSFORM ? "moved through its transform" : "moved with move_kinematic";
    }

    inline constexpr math::vec3 PLATE_CENTRE = math::vec3(0.0f, 1.75f, 0.0f);

    /// <summary>
    /// A kinematic plate of 4 x 0.5 x 4 m whose top face is y = 2, with nothing beneath it. One that may
    /// not sleep keeps what rests on it awake.
    /// </summary>
    [[nodiscard]] ecs::entity spawn_plate(physics_fixture &fixture, plate_drive drive, bool maySleep) {
        const ecs::entity plate = fixture.create_at(PLATE_CENTRE);
        physics::rigid_body body = {};
        body.motionType = physics::motion_type::KINEMATIC;
        body.flags = physics::rigid_body_flags::NONE;
        if (drive == plate_drive::TRANSFORM) {
            body.flags |= physics::rigid_body_flags::KINEMATIC_MOVES_WITH_TRANSFORM;
        }
        if (maySleep) {
            body.flags |= physics::rigid_body_flags::ALLOW_SLEEPING;
        }
        CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(plate, body));
        physics::box_collider slab = {};
        slab.halfExtents = math::vec3(2.0f, 0.25f, 2.0f);
        CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(plate, slab));
        return plate;
    }

    /// <summary>
    /// One step in which the plate is taken to 'pose'.
    /// </summary>
    void step_plate_to(physics_fixture &fixture, ecs::entity plate, plate_drive drive, const math::transform &pose) {
        if (drive == plate_drive::TRANSFORM) {
            scene::local_transform *local = fixture.world.get<scene::local_transform>(plate);
            REQUIRE(local != nullptr);
            local->position = pose.position;
            local->rotation = pose.rotation;
        } else {
            CONJURE_REQUIRE_OK(fixture.physics.move_kinematic(plate, pose));
        }
        fixture.run_step();
    }

    /// <summary>
    /// The crate on a plate that may not sleep, three seconds on: calm for six times as long as falling
    /// asleep takes, and awake still, because the plate is (REQUIREd, it is what the cases are about).
    /// </summary>
    [[nodiscard]] resting_scene build_calm_scene(physics_fixture &fixture, plate_drive drive) {
        resting_scene scene = {};
        scene.support = spawn_plate(fixture, drive, false);
        scene.sleeper = fixture.spawn_box(math::vec3(1.2f, 2.5f, 0.0f));
        scene.restHeight = 2.5f;
        fixture.run_steps(180);
        REQUIRE(fixture.physics.has_body(scene.sleeper));
        REQUIRE_FALSE(fixture.physics.is_sleeping(scene.sleeper));
        REQUIRE(fixture.position_of(scene.sleeper).y == doctest::Approx(scene.restHeight).epsilon(0.02));
        return scene;
    }

    /// <summary>
    /// Steps until the body sleeps and returns how many that took (REQUIREs fewer than 600).
    /// </summary>
    [[nodiscard]] u32 steps_until_asleep(physics_fixture &fixture, ecs::entity body) {
        u32 steps = 0;
        while (steps < 600 && !fixture.settled(body)) {
            fixture.run_step();
            ++steps;
        }
        REQUIRE(fixture.settled(body));
        return steps;
    }

    /// <summary>
    /// Takes the support from under the sleeper, in the way 'edit' names.
    /// </summary>
    void apply_edit(physics_fixture &fixture, ecs::entity support, support_edit edit) {
        const math::vec3 away = math::vec3(100.0f, 0.0f, 0.0f);
        switch (edit) {
            case support_edit::DESTROY:
                CONJURE_REQUIRE_OK(fixture.world.destroy_entity(support));
                break;
            case support_edit::REMOVE_COLLIDER:
                CONJURE_REQUIRE_OK(fixture.world.remove<physics::box_collider>(support));
                break;
            case support_edit::TELEPORT: {
                math::transform pose = {};
                pose.position = fixture.position_of(support) + away;
                CONJURE_REQUIRE_OK(fixture.physics.teleport(support, pose));
                break;
            }
            case support_edit::MOVE_TRANSFORM: {
                scene::local_transform *local = fixture.world.get<scene::local_transform>(support);
                REQUIRE(local != nullptr);
                local->position += away;
                break;
            }
            case support_edit::SHRINK: {
                physics::box_collider *collider = fixture.world.get<physics::box_collider>(support);
                REQUIRE(collider != nullptr);
                collider->halfExtents = math::vec3(0.2f);
                break;
            }
            case support_edit::SCALE_DOWN: {
                scene::local_transform *local = fixture.world.get<scene::local_transform>(support);
                REQUIRE(local != nullptr);
                local->scale = math::vec3(0.2f);
                break;
            }
            case support_edit::MAKE_TRIGGER: {
                physics::box_collider *collider = fixture.world.get<physics::box_collider>(support);
                REQUIRE(collider != nullptr);
                collider->isTrigger = true;
                break;
            }
            case support_edit::CHANGE_LAYER: {
                physics::rigid_body *body = fixture.world.get<physics::rigid_body>(support);
                REQUIRE(body != nullptr);
                body->layer = APART_LAYER;
                break;
            }
        }
    }
}

TEST_SUITE("physics/resting_bodies") {

    TEST_CASE("regression - #348 a body asleep on a support falls when the support goes or changes") {
        core::jobs::job_system jobs = {};
        for (const support_kind kind : SUPPORT_KINDS) {
            for (const support_edit edit : SUPPORT_EDITS) {
                if (!applies(kind, edit)) {
                    continue;
                }
                CAPTURE(name_of(kind));
                CAPTURE(name_of(edit));
                physics_fixture fixture(jobs, settings_with_apart_layer());
                const resting_scene scene = build_resting_scene(fixture, kind);

                apply_edit(fixture, scene.support, edit);
                fixture.run_steps(90);
                // In the air it falls 11 m in these 90 steps; the top crate of the stack lands at most
                // 0.5 m lower, on the ground or on what is left of the crate under it.
                CHECK(fixture.position_of(scene.sleeper).y < scene.restHeight - 0.25f);
            }
        }
    }

    TEST_CASE("regression - #348 the top crate of a sleeping stack falls when the bottom one is picked up") {
        // The example a player meets first: two crates have settled, the lower one is carried away.
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        (void)fixture.spawn_ground();
        const ecs::entity bottom = fixture.spawn_box(math::vec3(0.0f, 0.5f, 0.0f));
        const ecs::entity top = fixture.spawn_box(math::vec3(0.0f, 1.5f, 0.0f));
        run_until_asleep(fixture, top);
        run_until_asleep(fixture, bottom);

        math::transform carried = {};
        carried.position = math::vec3(3.0f, 1.2f, 0.0f);
        CONJURE_REQUIRE_OK(fixture.physics.teleport(bottom, carried));
        fixture.run_step();
        CHECK_FALSE(fixture.physics.is_sleeping(top));
        fixture.run_steps(90);
        CHECK(fixture.position_of(top).y == doctest::Approx(0.5f).epsilon(0.02));
    }

    TEST_CASE("regression - #348 a support that goes between two pushes wakes what slept on it at once") {
        // An entity destroyed, or stripped of its colliders, outside the push: no later call has to come by
        // for the bodies on it, so is_sleeping answers for the world as it is now.
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        const ecs::entity pad = fixture.create_at(math::vec3(0.0f, 0.5f, 0.0f));
        physics::box_collider slab = {};
        slab.halfExtents = math::vec3(1.0f, 0.5f, 1.0f);
        CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(pad, slab));
        const ecs::entity sleeper = fixture.spawn_box(math::vec3(0.0f, 1.5f, 0.0f));
        run_until_asleep(fixture, sleeper);

        SUBCASE("the entity is destroyed") {
            CONJURE_REQUIRE_OK(fixture.world.destroy_entity(pad));
        }
        SUBCASE("its only collider is removed") {
            CONJURE_REQUIRE_OK(fixture.world.remove<physics::box_collider>(pad));
        }
        CHECK_FALSE(fixture.physics.is_sleeping(sleeper));
        fixture.run_steps(60);
        CHECK(fixture.position_of(sleeper).y < 1.0f);
    }

    TEST_CASE("regression - #348 a body asleep where a static support arrives is pushed out of it") {
        // A platform that moves or grows into a sleeping box: neither is awake, so Jolt would never look at
        // the pair and the box would stay inside the platform.
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        (void)fixture.spawn_ground();
        const ecs::entity sleeper = fixture.spawn_box(math::vec3(0.0f, 0.5f, 0.0f));
        const auto arrives = [&](bool withRigidBody) {
            // A platform of 3 x 0.5 x 3 m beside the box, its top face at y = 0.5.
            const ecs::entity platform = fixture.create_at(math::vec3(4.0f, 0.25f, 0.0f));
            if (withRigidBody) {
                physics::rigid_body body = {};
                body.motionType = physics::motion_type::STATIC;
                CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(platform, body));
            }
            physics::box_collider slab = {};
            slab.halfExtents = math::vec3(1.5f, 0.25f, 1.5f);
            CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(platform, slab));
            run_until_asleep(fixture, sleeper);

            SUBCASE("it moves under the box") {
                scene::local_transform *local = fixture.world.get<scene::local_transform>(platform);
                REQUIRE(local != nullptr);
                local->position.x = 0.0f;
            }
            SUBCASE("it is teleported under the box") {
                math::transform pose = {};
                pose.position = math::vec3(0.0f, 0.25f, 0.0f);
                CONJURE_REQUIRE_OK(fixture.physics.teleport(platform, pose));
            }
            SUBCASE("it grows until it reaches the box") {
                physics::box_collider *collider = fixture.world.get<physics::box_collider>(platform);
                REQUIRE(collider != nullptr);
                collider->halfExtents = math::vec3(5.0f, 0.25f, 1.5f);
            }
            fixture.run_steps(120);
            // Half of the box was inside the platform: it ends on top of it.
            CHECK(fixture.position_of(sleeper).y > 0.9f);
        };
        SUBCASE("a static body") {
            arrives(true);
        }
        SUBCASE("colliders without a rigid_body") {
            arrives(false);
        }
    }

    TEST_CASE("regression - #348 only the sleepers that touch the changed space are woken") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs, settings_with_apart_layer());
        (void)fixture.spawn_ground();
        // A pad with a box on it, a second box on the ground 6 m away, and a box on the "apart" layer
        // that rests on the ground inside the pad: it does not collide with the pad.
        physics::rigid_body groundBody = {};
        groundBody.motionType = physics::motion_type::STATIC;
        groundBody.layer = APART_LAYER;
        const ecs::entity apartGround = fixture.create_at(math::vec3(0.0f, -0.5f, 0.0f));
        CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(apartGround, groundBody));
        physics::box_collider groundSlab = {};
        groundSlab.halfExtents = math::vec3(50.0f, 0.5f, 50.0f);
        CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(apartGround, groundSlab));
        // The layer table: "apart" collides with itself, so the apart box rests on the apart ground.
        const ecs::entity pad =
          fixture.spawn_box(math::vec3(0.0f, 0.5f, 0.0f), physics::motion_type::STATIC, math::vec3(1.0f, 0.5f, 1.0f));
        const ecs::entity onPad = fixture.spawn_box(math::vec3(0.0f, 1.5f, 0.0f));
        const ecs::entity farAway = fixture.spawn_box(math::vec3(6.0f, 0.5f, 0.0f));
        const ecs::entity inside = fixture.spawn_box(
          math::vec3(0.5f, 0.25f, 0.5f),
          physics::motion_type::DYNAMIC,
          math::vec3(0.25f),
          APART_LAYER
        );
        run_until_asleep(fixture, onPad);
        run_until_asleep(fixture, farAway);
        run_until_asleep(fixture, inside);
        REQUIRE(fixture.position_of(inside).y == doctest::Approx(0.25f).epsilon(0.02));

        SUBCASE("the pad is destroyed") {
            CONJURE_REQUIRE_OK(fixture.world.destroy_entity(pad));
        }
        SUBCASE("the pad is moved away") {
            scene::local_transform *local = fixture.world.get<scene::local_transform>(pad);
            REQUIRE(local != nullptr);
            local->position.z = 30.0f;
        }
        SUBCASE("the pad shrinks") {
            physics::box_collider *collider = fixture.world.get<physics::box_collider>(pad);
            REQUIRE(collider != nullptr);
            collider->halfExtents = math::vec3(0.1f, 0.5f, 0.1f);
        }
        fixture.run_step();
        CHECK_FALSE(fixture.physics.is_sleeping(onPad));
        CHECK(fixture.physics.is_sleeping(farAway));
        CHECK(fixture.physics.is_sleeping(inside));
    }

    TEST_CASE("physics_world - a trigger that moves, grows or goes wakes no sleeping body") {
        // Nothing rests on a trigger, so the sleepers inside one stay asleep whatever happens to it. No
        // regression: it holds the waking of #348 to the supports.
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        (void)fixture.spawn_ground();
        const ecs::entity sleeper = fixture.spawn_box(math::vec3(0.0f, 0.5f, 0.0f));
        const ecs::entity zone = fixture.spawn_static_trigger(math::vec3(0.0f, 0.5f, 0.0f), math::vec3(2.0f));
        run_until_asleep(fixture, sleeper);

        SUBCASE("the trigger is destroyed") {
            CONJURE_REQUIRE_OK(fixture.world.destroy_entity(zone));
        }
        SUBCASE("the trigger is moved") {
            scene::local_transform *local = fixture.world.get<scene::local_transform>(zone);
            REQUIRE(local != nullptr);
            local->position.x = 1.0f;
        }
        SUBCASE("the trigger is resized") {
            physics::box_collider *collider = fixture.world.get<physics::box_collider>(zone);
            REQUIRE(collider != nullptr);
            collider->halfExtents = math::vec3(3.0f);
        }
        fixture.run_step();
        CHECK(fixture.physics.is_sleeping(sleeper));
    }

    TEST_CASE("physics_world - a body asleep on a plate that follows its transform falls when the plate leaves") {
        // No regression: plate and box are both asleep here. The move wakes the plate, and the contact it
        // still has at the start of the step that carries it away wakes the box, which is Jolt's own doing.
        // A plate that may not sleep is another matter: the box on it is awake and calm, and Jolt wakes
        // nobody who is awake (the lift cases below).
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        const ecs::entity plate = fixture.create_at(math::vec3(0.0f, 1.75f, 0.0f));
        physics::rigid_body body = {};
        body.motionType = physics::motion_type::KINEMATIC;
        body.flags =
          physics::rigid_body_flags::KINEMATIC_MOVES_WITH_TRANSFORM | physics::rigid_body_flags::ALLOW_SLEEPING;
        CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(plate, body));
        physics::box_collider slab = {};
        slab.halfExtents = math::vec3(2.0f, 0.25f, 2.0f);
        CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(plate, slab));
        const ecs::entity sleeper = fixture.spawn_box(math::vec3(0.0f, 2.5f, 0.0f));
        run_until_asleep(fixture, sleeper);
        run_until_asleep(fixture, plate);

        scene::local_transform *local = fixture.world.get<scene::local_transform>(plate);
        REQUIRE(local != nullptr);
        SUBCASE("in one jump") {
            local->position.x += 100.0f;
        }
        SUBCASE("downwards, faster than the box falls") {
            local->position.y -= 5.0f;
        }
        fixture.run_steps(90);
        CHECK(fixture.position_of(sleeper).y < 2.25f);
    }

    TEST_CASE("regression - #348 waking the bodies on a support that moves costs the push no allocation") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        (void)fixture.spawn_ground();
        const ecs::entity pad =
          fixture.spawn_box(math::vec3(0.0f, 0.5f, 0.0f), physics::motion_type::STATIC, math::vec3(1.0f, 0.5f, 1.0f));
        std::array<ecs::entity, 4> sleepers = {};
        for (u32 index = 0; index < sleepers.size(); ++index) {
            const f32 offset = index % 2 == 0 ? -0.5f : 0.5f;
            sleepers[index] = fixture.spawn_box(
              math::vec3(offset, 1.25f, index < 2 ? -0.5f : 0.5f),
              physics::motion_type::DYNAMIC,
              math::vec3(0.25f)
            );
        }
        for (const ecs::entity sleeper : sleepers) {
            run_until_asleep(fixture, sleeper);
        }
        scene::local_transform *local = fixture.world.get<scene::local_transform>(pad);
        REQUIRE(local != nullptr);
        local->position.z = 30.0f;
        CONJURE_CHECK_NO_ALLOCATIONS(fixture.physics.push_transforms(STEP));
        for (const ecs::entity sleeper : sleepers) {
            CHECK_FALSE(fixture.physics.is_sleeping(sleeper));
        }
    }

    TEST_CASE("regression - #348 a calm body on a plate that may not sleep falls when the plate goes or changes") {
        // The box is awake, so nothing has to wake it, and still it would hang: its sleep timer ran out
        // long ago, and the first step without the plate puts it to sleep 3 mm under where it stood.
        core::jobs::job_system jobs = {};
        for (const support_edit edit : SUPPORT_EDITS) {
            CAPTURE(name_of(edit));
            physics_fixture fixture(jobs, settings_with_apart_layer());
            const resting_scene scene = build_calm_scene(fixture, plate_drive::MOVE_COMMAND);

            apply_edit(fixture, scene.support, edit);
            fixture.run_steps(90);
            CHECK(fixture.position_of(scene.sleeper).y < scene.restHeight - 0.25f);
        }
    }

    TEST_CASE("regression - #348 a body about to fall asleep falls when its support goes") {
        // On an ordinary static slab: in the last steps before the box sleeps it is awake with a timer that
        // has all but run out. How many steps falling asleep takes is measured, not assumed.
        core::jobs::job_system jobs = {};
        u32 stepsToSleep = 0;
        {
            physics_fixture fixture(jobs);
            (void)spawn_slab(fixture, support_kind::STATIC_BODY);
            stepsToSleep = steps_until_asleep(fixture, fixture.spawn_box(math::vec3(1.2f, 2.5f, 0.0f)));
        }
        REQUIRE(stepsToSleep > 5);
        const auto edits = {support_edit::DESTROY, support_edit::TELEPORT, support_edit::MAKE_TRIGGER};
        for (u32 early = 1; early <= 5; ++early) {
            for (const support_edit edit : edits) {
                CAPTURE(stepsToSleep);
                CAPTURE(early);
                CAPTURE(name_of(edit));
                physics_fixture fixture(jobs);
                const ecs::entity slab = spawn_slab(fixture, support_kind::STATIC_BODY);
                const ecs::entity box = fixture.spawn_box(math::vec3(1.2f, 2.5f, 0.0f));
                fixture.run_steps(stepsToSleep - early);
                REQUIRE_FALSE(fixture.physics.is_sleeping(box));

                apply_edit(fixture, slab, edit);
                fixture.run_steps(90);
                CHECK(fixture.position_of(box).y < 2.25f);
            }
        }
    }

    TEST_CASE("regression - #348 a crate on a lift that may not sleep goes down with the lift") {
        // The lift leaves faster than the crate falls in its first step, so the two part at once. From
        // 1 m/s on the crate used to stay where the lift had been.
        core::jobs::job_system jobs = {};
        for (const plate_drive drive : PLATE_DRIVES) {
            for (const f32 speed : {1.0f, 2.0f, 6.0f}) {
                CAPTURE(name_of(drive));
                CAPTURE(speed);
                physics_fixture fixture(jobs);
                const resting_scene scene = build_calm_scene(fixture, drive);

                math::transform pose = {};
                pose.position = PLATE_CENTRE;
                for (u32 step = 0; step < 60; ++step) {
                    pose.position.y -= speed * STEP;
                    step_plate_to(fixture, scene.support, drive, pose);
                }
                // The lift went down by 'speed' metres in that second, and a crate in free fall by 4.9 m.
                CHECK(fixture.position_of(scene.sleeper).y < scene.restHeight - 0.5f * speed);
            }
        }
    }

    TEST_CASE("regression - #348 a crate on a plate that may not sleep falls when the plate is pulled away") {
        core::jobs::job_system jobs = {};
        enum class pull : u8 {
            SIDEWAYS,   // at 30 m/s
            JUMP,       // 100 m in one step
            TRAPDOOR,   // swings open about its own centre: the half the crate stands on goes down at 3.6 m/s
        };
        for (const plate_drive drive : PLATE_DRIVES) {
            for (const pull way : {pull::SIDEWAYS, pull::JUMP, pull::TRAPDOOR}) {
                CAPTURE(name_of(drive));
                CAPTURE(static_cast<u32>(way));
                physics_fixture fixture(jobs);
                const resting_scene scene = build_calm_scene(fixture, drive);
                math::transform pose = {};
                pose.position = PLATE_CENTRE;

                const u32 steps = way == pull::JUMP ? 1u : 30u;
                for (u32 step = 0; step < steps; ++step) {
                    switch (way) {
                        case pull::SIDEWAYS:
                            pose.position.x -= 30.0f * STEP;
                            break;
                        case pull::JUMP:
                            pose.position.x -= 100.0f;
                            break;
                        case pull::TRAPDOOR:
                            pose.rotation =
                              glm::angleAxis(-3.0f * STEP * static_cast<f32>(step + 1), math::vec3(0.0f, 0.0f, 1.0f));
                            break;
                    }
                    step_plate_to(fixture, scene.support, drive, pose);
                }
                fixture.run_steps(60);
                CHECK(fixture.position_of(scene.sleeper).y < scene.restHeight - 0.25f);
            }
        }
    }

    TEST_CASE("regression - #348 a crate on a kinematic body that is given a velocity goes with it") {
        // The third way to set a kinematic body going: no move, a velocity that stays.
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        const resting_scene scene = build_calm_scene(fixture, plate_drive::MOVE_COMMAND);
        const math::vec3 down = math::vec3(0.0f, -2.0f, 0.0f);

        SUBCASE("with set_linear_velocity") {
            CONJURE_REQUIRE_OK(fixture.physics.set_linear_velocity(scene.support, down));
        }
        SUBCASE("through rigid_body") {
            physics::rigid_body *body = fixture.world.get<physics::rigid_body>(scene.support);
            REQUIRE(body != nullptr);
            body->linearVelocity = down;
        }
        fixture.run_steps(60);
        // The plate went down 2 m and the crate rides on it again.
        CHECK(fixture.position_of(scene.sleeper).y < scene.restHeight - 1.0f);
    }

    TEST_CASE("regression - #348 a crate on a lift that waited goes down with it, however long the wait") {
        // The lift may sleep here, which is the default. It goes up, waits and goes down again. When it
        // leaves in the steps just before the crate falls asleep, the crate is awake with a timer that has
        // nearly run out. How long falling asleep takes at the top is measured, not assumed.
        core::jobs::job_system jobs = {};
        const plate_drive drive = plate_drive::TRANSFORM;
        const auto rideUp = [&](physics_fixture &fixture, ecs::entity lift) {
            math::transform pose = {};
            pose.position = PLATE_CENTRE;
            for (u32 step = 0; step < 30; ++step) {
                pose.position.y += 2.0f * STEP;
                step_plate_to(fixture, lift, drive, pose);
            }
            return pose;
        };
        u32 stepsToSleep = 0;
        {
            physics_fixture fixture(jobs);
            const ecs::entity lift = spawn_plate(fixture, drive, true);
            const ecs::entity crate = fixture.spawn_box(math::vec3(1.2f, 2.5f, 0.0f));
            (void)rideUp(fixture, lift);
            stepsToSleep = steps_until_asleep(fixture, crate);
        }
        REQUIRE(stepsToSleep > 8);
        for (u32 wait = stepsToSleep - 8; wait <= stepsToSleep + 2; ++wait) {
            CAPTURE(stepsToSleep);
            CAPTURE(wait);
            physics_fixture fixture(jobs);
            const ecs::entity lift = spawn_plate(fixture, drive, true);
            const ecs::entity crate = fixture.spawn_box(math::vec3(1.2f, 2.5f, 0.0f));
            math::transform pose = rideUp(fixture, lift);
            fixture.run_steps(wait);
            const f32 top = fixture.position_of(crate).y;

            for (u32 step = 0; step < 60; ++step) {
                pose.position.y -= 2.0f * STEP;
                step_plate_to(fixture, lift, drive, pose);
            }
            // The lift went down 2 m, and the crate with it.
            CHECK(fixture.position_of(crate).y < top - 1.0f);
        }
    }

    TEST_CASE("physics_world - a kinematic body that keeps moving wakes nothing beside it") {
        // What rides on a body that keeps going one way is not calm, so only the push in which a body starts to
        // move looks for bodies to wake, and a thousand plates that keep moving cost the push nothing. A
        // turntable shows it: its bounding box is wider than the plate while it is turned, and a box asleep
        // in a corner of that box, which the plate never touches, stays asleep through every turn.
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        (void)fixture.spawn_ground();
        const ecs::entity turntable =
          fixture.spawn_following_plate(math::vec3(0.0f, 0.35f, 0.0f), math::vec3(2.0f, 0.25f, 2.0f));
        // The corners of the plate pass at 2.83 m from the centre; the box begins at 3.04 m.
        const ecs::entity beside =
          fixture.spawn_box(math::vec3(2.4f, 0.25f, 2.4f), physics::motion_type::DYNAMIC, math::vec3(0.25f));
        run_until_asleep(fixture, beside);

        scene::local_transform *local = fixture.world.get<scene::local_transform>(turntable);
        REQUIRE(local != nullptr);
        for (u32 step = 0; step < 240; ++step) {
            local->rotation = glm::angleAxis(1.0f * STEP * static_cast<f32>(step + 1), math::vec3(0.0f, 1.0f, 0.0f));
            fixture.run_step();
            REQUIRE(fixture.physics.is_sleeping(beside));
        }
    }

    TEST_CASE("regression - #348 a sleeping body put on a layer that collides with nothing falls") {
        // A crate turned into a ghost: its new layer collides neither with the floor nor with itself, so
        // no look around the crate would find the crate.
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs, settings_with_ghost_layer());
        (void)fixture.spawn_ground();
        const ecs::entity crate = fixture.spawn_box(math::vec3(0.0f, 0.5f, 0.0f));
        run_until_asleep(fixture, crate);

        physics::rigid_body *body = fixture.world.get<physics::rigid_body>(crate);
        REQUIRE(body != nullptr);
        body->layer = GHOST_LAYER;
        fixture.run_steps(60);
        CHECK(fixture.position_of(crate).y < 0.0f);
    }

    TEST_CASE("regression - #348 a body asleep in the air falls when its rigid_body stops holding it there") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        const ecs::entity hovering = fixture.create_at(math::vec3(0.0f, 5.0f, 0.0f));
        physics::rigid_body authored = {};
        const auto spawn = [&] {
            CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(hovering, authored));
            CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(hovering, physics::box_collider()));
            run_until_asleep(fixture, hovering);
            REQUIRE(fixture.position_of(hovering).y == doctest::Approx(5.0f));
        };
        physics::rigid_body *body = nullptr;

        SUBCASE("a gravity factor of 0 becomes 1") {
            authored.gravityFactor = 0.0f;
            spawn();
            body = fixture.world.get<physics::rigid_body>(hovering);
            REQUIRE(body != nullptr);
            body->gravityFactor = 1.0f;
        }
        SUBCASE("the lock on the axis it would fall along is cleared") {
            authored.flags |= physics::rigid_body_flags::LOCK_TRANSLATION_Y;
            spawn();
            body = fixture.world.get<physics::rigid_body>(hovering);
            REQUIRE(body != nullptr);
            body->flags = body->flags & ~physics::rigid_body_flags::LOCK_TRANSLATION_Y;
        }
        fixture.run_steps(60);
        CHECK(fixture.position_of(hovering).y < 1.0f);
    }

    TEST_CASE("regression - #348 a new gravity wakes the bodies that sleep") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        (void)fixture.spawn_ground();
        const ecs::entity crate = fixture.spawn_box(math::vec3(0.0f, 0.5f, 0.0f));
        run_until_asleep(fixture, crate);

        SUBCASE("turned upside down, the crate falls upwards") {
            CONJURE_REQUIRE_OK(fixture.physics.set_gravity(math::vec3(0.0f, GRAVITY, 0.0f)));
            fixture.run_steps(60);
            CHECK(fixture.position_of(crate).y > 4.0f);
        }
        SUBCASE("the gravity there already is wakes nobody") {
            CONJURE_REQUIRE_OK(fixture.physics.set_gravity(fixture.physics.gravity()));
            fixture.run_step();
            CHECK(fixture.physics.is_sleeping(crate));
        }
        SUBCASE("two calls in a frame that end on the gravity there was wake nobody") {
            // Two systems that set the gravity in turn, the second undoing the first: nothing changes
            // between two steps, and a wake for each call would keep every body awake for good.
            const math::vec3 before = fixture.physics.gravity();
            CONJURE_REQUIRE_OK(fixture.physics.set_gravity(math::vec3(0.0f, GRAVITY, 0.0f)));
            CONJURE_REQUIRE_OK(fixture.physics.set_gravity(before));
            fixture.run_step();
            CHECK(fixture.physics.gravity() == before);
            CHECK(fixture.physics.is_sleeping(crate));
        }
    }

    TEST_CASE("regression - #348 a body that is moved and put to sleep in the same frame stays asleep") {
        // The wake pass woke the body that had changed as well: it lies in the space its own change noted.
        // Parked in the air and put to sleep, as an object pool does, it woke at the end of the push and
        // fell.
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        (void)fixture.spawn_ground();
        const ecs::entity crate = fixture.spawn_box(math::vec3(0.0f, 0.5f, 0.0f));
        fixture.run_steps(5);
        const math::vec3 store = math::vec3(20.0f, 30.0f, 0.0f);
        SUBCASE("with teleport()") {
            math::transform pose = {};
            pose.position = store;
            CONJURE_REQUIRE_OK(fixture.physics.teleport(crate, pose));
        }
        SUBCASE("through its local_transform") {
            scene::local_transform *local = fixture.world.get<scene::local_transform>(crate);
            REQUIRE(local != nullptr);
            local->position = store;
        }
        CONJURE_REQUIRE_OK(fixture.physics.sleep(crate));
        fixture.run_step();
        CHECK(fixture.physics.is_sleeping(crate));
        fixture.run_steps(60);
        CHECK(fixture.physics.is_sleeping(crate));
        CHECK(fixture.position_of(crate).y == doctest::Approx(store.y));
    }
}
