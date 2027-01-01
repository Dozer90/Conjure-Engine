#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/approx.h"
#include "conjure/testing/doctest.h"
#include "conjure/testing/log_capture.h"
#include "drawn_poses.h"
#include "physics_test_fixture.h"

#include "conjure/core/json/document.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/math/ray.h"
#include "conjure/core/math/transform.h"
#include "conjure/core/reflect/field_info.h"
#include "conjure/core/reflect/type_info.h"
#include "conjure/ecs/entity_archive.h"
#include "conjure/physics/character_controller.h"
#include "conjure/physics/components.h"
#include "conjure/physics/contact_events.h"
#include "conjure/physics/physics_error.h"
#include "conjure/scene/components.h"
#include "conjure/scene/scene_serializer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <memory>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

using namespace conjure;
using namespace physics_test;

namespace {

    /// <summary>
    /// A static box rotated about z by 'degrees' so its top face is a slope rising along +x; the slope
    /// surface passes through the origin.
    /// </summary>
    [[nodiscard]] ecs::entity spawn_slope(physics_fixture &fixture, f32 degrees) {
        const f32 half = 20.0f;
        const math::quat rotation = glm::angleAxis(math::radians(degrees), math::vec3(0.0f, 0.0f, 1.0f));
        // Centre the box one half-thickness below the surface along the slope normal.
        const math::vec3 normal = rotation * math::vec3(0.0f, 1.0f, 0.0f);
        const ecs::entity slope = fixture.create_at(-normal * 0.5f);
        scene::local_transform *local = fixture.world.get<scene::local_transform>(slope);
        REQUIRE(local != nullptr);
        local->rotation = rotation;
        physics::rigid_body body = {};
        body.motionType = physics::motion_type::STATIC;
        REQUIRE(fixture.world.add<physics::rigid_body>(slope, body).has_value());
        physics::box_collider collider = {};
        collider.halfExtents = math::vec3(half, 0.5f, half);
        REQUIRE(fixture.world.add<physics::box_collider>(slope, collider).has_value());
        return slope;
    }

    void drive(physics_fixture &fixture, ecs::entity character, const math::vec3 &velocity, u32 steps) {
        for (u32 step = 0; step < steps; ++step) {
            physics::character_controller *controller = fixture.world.get<physics::character_controller>(character);
            REQUIRE(controller != nullptr);
            controller->velocity.x = velocity.x;
            controller->velocity.z = velocity.z;
            if (velocity.y != 0.0f) {
                controller->velocity.y = velocity.y;
            }
            fixture.run_step();
        }
    }

    /// <summary>
    /// How a test moves its platform: by writing its local_transform (a kinematic body with
    /// KINEMATIC_MOVES_WITH_TRANSFORM, whose velocity the push derives from the move) or by setting the
    /// velocity of a plain kinematic body.
    /// </summary>
    enum class platform_drive : u8 {
        TRANSFORM,
        VELOCITY
    };

    struct moving_platform {
        ecs::entity entity = {};
        platform_drive drive = platform_drive::TRANSFORM;
    };

    /// <summary>
    /// The speed the platform tests move their platform at, along x.
    /// </summary>
    const math::vec3 PLATFORM_VELOCITY = math::vec3(2.0f, 0.0f, 0.0f);

    /// <summary>
    /// A kinematic slab of 20 x 0.5 x 8 m centred on the y axis, its top face at y = 0.
    /// </summary>
    [[nodiscard]] moving_platform spawn_platform(physics_fixture &fixture, platform_drive drive) {
        const math::vec3 centre = math::vec3(0.0f, -0.25f, 0.0f);
        const math::vec3 halfExtents = math::vec3(10.0f, 0.25f, 4.0f);
        moving_platform created = {};
        created.drive = drive;
        created.entity = drive == platform_drive::TRANSFORM
          ? fixture.spawn_following_plate(centre, halfExtents)
          : fixture.spawn_box(centre, physics::motion_type::KINEMATIC, halfExtents);
        return created;
    }

    /// <summary>
    /// One fixed step during which the platform moves at 'velocity'.
    /// </summary>
    void step_platform(physics_fixture &fixture, const moving_platform &moving, const math::vec3 &velocity) {
        if (moving.drive == platform_drive::TRANSFORM) {
            scene::local_transform *local = fixture.world.get<scene::local_transform>(moving.entity);
            REQUIRE(local != nullptr);
            local->position += velocity * STEP;
        } else {
            CONJURE_REQUIRE_OK(fixture.physics.set_linear_velocity(moving.entity, velocity));
        }
        fixture.run_step();
    }

    /// <summary>
    /// 'steps' fixed steps during which the platform moves at 'velocity'.
    /// </summary>
    void ride(
      physics_fixture &fixture,
      const moving_platform &moving,
      u32 steps,
      const math::vec3 &velocity = PLATFORM_VELOCITY
    ) {
        for (u32 step = 0; step < steps; ++step) {
            CAPTURE(step);
            step_platform(fixture, moving, velocity);
        }
    }

    /// <summary>
    /// Runs the body once per way of moving a platform, as SUBCASEs.
    /// </summary>
    template <typename Callable>
    void for_each_platform_drive(Callable &&body) {
        SUBCASE("a platform that follows its local_transform") {
            body(platform_drive::TRANSFORM);
        }
        SUBCASE("a kinematic platform with a velocity") {
            body(platform_drive::VELOCITY);
        }
    }

    /// <summary>
    /// Where the character is relative to the platform, both straight from Jolt.
    /// </summary>
    [[nodiscard]] math::vec3 offset_on(
      const physics_fixture &fixture,
      ecs::entity character,
      const moving_platform &moving
    ) {
        return fixture.position_of(character) - fixture.position_of(moving.entity);
    }

    [[nodiscard]] const physics::character_controller &controller_of(
      const physics_fixture &fixture,
      ecs::entity character
    ) {
        const physics::character_controller *controller = fixture.world.get<physics::character_controller>(character);
        REQUIRE(controller != nullptr);
        return *controller;
    }

    void grip(physics_fixture &f, ecs::entity entity, f32 friction) {
        physics::physics_material material = {};
        material.friction = friction;
        CONJURE_REQUIRE_OK(f.world.add<physics::physics_material>(entity, material));
    }

    [[nodiscard]] ecs::entity slider(physics_fixture &f, f32 friction, math::vec3 start = math::vec3(0.0f)) {
        physics::character_controller settings = {};
        settings.slideOnMovingGround = true;
        const auto rider = f.spawn_character(start, settings);
        grip(f, rider, friction);
        return rider;
    }

    struct head_load {
        ecs::entity character = {};
        ecs::entity crate = {};
        f32 half = 0.5f;
    };

    [[nodiscard]] bool still_on_head(const physics_fixture &fixture, const head_load &load) {
        for (const physics::contact_event &event : fixture.physics.contact_events()) {
            if (event.kind == physics::contact_kind::STAY && involves(event, load.character, load.crate)) {
                const math::vec3 offset = fixture.position_of(load.crate) - fixture.position_of(load.character);
                return offset.y > controller_of(fixture, load.character).height + load.half - 0.05f;
            }
        }
        return false;
    }

    // Leave the box free to slide and turn. Give the calm body time to run out its sleep timer while
    // the inner capsule keeps the pair awake. The spawn order also exercises both contact normal signs.
    [[nodiscard]] head_load rest_on_head(
      physics_fixture &fixture,
      f32 half,
      f32 mass = 1.0f,
      bool boxFirst = false
    ) {
        (void)fixture.spawn_ground();
        const physics::character_controller controller = {};
        const math::vec3 centre(0.0f, controller.height + controller.padding + half + 0.05f, 0.0f);
        head_load load = {};
        load.half = half;
        if (!boxFirst) {
            load.character = fixture.spawn_character(math::vec3(0.0f));
        }
        load.crate = fixture.spawn_box(centre, physics::motion_type::DYNAMIC, math::vec3(half));
        CONJURE_REQUIRE_NOT_NULL(fixture.world.get<physics::rigid_body>(load.crate)).mass = mass;
        if (boxFirst) {
            load.character = fixture.spawn_character(math::vec3(0.0f));
        }
        fixture.run_steps(120);
        CHECK(still_on_head(fixture, load));
        CHECK_FALSE(fixture.physics.is_sleeping(load.crate));
        return load;
    }

    void check_on_floor(physics_fixture &fixture, const head_load &load) {
        fixture.run_steps(300);
        CHECK(fixture.settled(load.crate));
        CHECK(std::abs(fixture.position_of(load.crate).y - load.half) < 0.03f);
    }

    void check_support_lost(physics_fixture &fixture, const head_load &load) {
        const f32 before = fixture.position_of(load.crate).y;
        fixture.run_step();
        CHECK_FALSE(fixture.physics.is_sleeping(load.crate));
        fixture.run_steps(6);
        CHECK(fixture.position_of(load.crate).y < before - 0.05f);
        check_on_floor(fixture, load);
    }

    /// <summary>
    /// The character_controller of archive entry 'entry'.
    /// </summary>
    [[nodiscard]] physics::character_controller controller_in(const ecs::entity_archive &archive, u32 entry) {
        const ecs::component_id id = archive.registry().id_of<physics::character_controller>();
        const std::span<const std::byte> bytes = archive.component_bytes(entry, id);
        REQUIRE(bytes.size() == sizeof(physics::character_controller));
        physics::character_controller controller = {};
        std::memcpy(&controller, bytes.data(), sizeof(controller));
        return controller;
    }

    /// <summary>
    /// The archive of a file written before the slope limit was stored in radians, three characters: 30
    /// degrees with a radius, an infinite limit (what the archive writes for one), and an entity that also
    /// has the current field.
    /// </summary>
    constexpr std::string_view OLD_ARCHIVE = R"("archive":{"entities":[
        {"components":{"conjure.physics.character_controller":{"radius":0.5,"maxSlopeAngleDegrees":30.0}}},
        {"components":{"conjure.physics.character_controller":{"maxSlopeAngleDegrees":"inf"}}},
        {"components":{"conjure.physics.character_controller":{"maxSlopeAngleDegrees":60,"maxSlopeAngleRadians":0.25}}}
    ]})";

    /// <summary>
    /// A whole file of the given format around OLD_ARCHIVE.
    /// </summary>
    [[nodiscard]] core::json::document old_file(std::string_view format) {
        const std::string text = std::string(R"({"format":")") + std::string(format) + R"(","version":1,"name":"old",)"
          + std::string(OLD_ARCHIVE) + "}";
        core::result<core::json::document> parsed = core::json::document::parse(text);
        REQUIRE(parsed.has_value());
        return std::move(parsed.value());
    }

    [[nodiscard]] f64 radians_of(f64 degrees) noexcept {
        return degrees * std::numbers::pi / 180.0;
    }
}

TEST_SUITE("physics/character_controller") {

    TEST_CASE("character_controller - old files keep riding and carry sideways speed") {
        static_assert(offsetof(physics::character_controller, rideMovingGround) == 30);
        static_assert(offsetof(physics::character_controller, whenLeavingAPlatform) == 31);
        ecs::component_registry registry = {};
        register_physics_test_components(registry);
        const auto file = old_file(scene::SCENE_FORMAT_NAME);
        const auto document = scene::scene_serializer::parse_document(file.root(), registry);
        CONJURE_REQUIRE_OK(document);
        const auto old = controller_in(*document.value().archive, 0);
        CHECK(old.rideMovingGround);
        CHECK_FALSE(old.slideOnMovingGround);
        CHECK(old.counterSlide == 0.5f);
        CHECK(old.whenLeavingAPlatform == physics::platform_leave::KEEP_SIDEWAYS_SPEED);
        const auto info = core::reflect::describe_struct<physics::character_controller>();
        CHECK(info.find_field("rideMovingGround") != nullptr);
        CHECK(info.find_field("slideOnMovingGround") != nullptr);
        const auto *counter = info.find_field("counterSlide");
        REQUIRE(counter != nullptr);
        CHECK(counter->attributes.min == 0.0);
        CHECK(counter->attributes.max == 1.0);
        CHECK(info.find_field("whenLeavingAPlatform") != nullptr);
    }

    TEST_CASE("character_controller - sliding off matches full carry bit for bit through turns and a jump") {
        // Drive a second run by hand with the pre-slide rule. Feed exactly the deck speed when grounded
        // and retain the take-off speed until landing. Both runs sweep the same capsule on the same deck.
        core::jobs::job_system jobs = {};
        const auto trace = [&](bool automatic) {
            physics_fixture f(jobs);
            const auto deck = spawn_platform(f, platform_drive::VELOCITY);
            physics::character_controller settings = {};
            settings.rideMovingGround = automatic;
            const auto rider = f.spawn_character(math::vec3(0.0f), settings);
            f.run_steps(10);
            const math::vec3 across(0.0f, 0.0f, 1.0f);
            const math::vec3 stop(0.0f);
            math::vec3 carry(0.0f);
            std::array<math::vec3, 100> path = {};
            for (usize i = 0; i < path.size(); ++i) {
                const auto speed = i < 12 ? PLATFORM_VELOCITY : i < 20 ? stop : i < 32 ? across :
                  i < 42 ? -PLATFORM_VELOCITY : i < 80 ? stop : across;
                if (controller_of(f, rider).ground == physics::ground_state::ON_GROUND) {
                    carry = speed;
                }
                if (i == 39) {
                    REQUIRE(f.physics.character_try_jump(rider, 2.0f));
                }
                auto &body = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::character_controller>(rider));
                body.velocity.x = automatic ? 0.0f : carry.x;
                body.velocity.z = automatic ? 0.0f : carry.z;
                step_platform(f, deck, speed);
                path[i] = f.position_of(rider);
            }
            CHECK(path[50].y > path[38].y + 0.1f);
            CHECK(path[50].x < path[41].x - 0.2f);
            CHECK(controller_of(f, rider).groundEntity == deck.entity);
            return path;
        };
        const auto reference = trace(false);
        const auto riding = trace(true);
        static_assert(sizeof(math::vec3) == 3 * sizeof(f32));
        for (usize i = 0; i < riding.size(); ++i) {
            CAPTURE(i);
            CHECK(std::memcmp(&reference[i], &riding[i], sizeof(math::vec3)) == 0);
        }
    }

    TEST_CASE("character_controller - a standing slider and a loose box gain speed from the same two materials") {
        // The box is low and wide so it can slide without tipping. No moving_platform assist or joint.
        core::jobs::job_system jobs = {};
        const auto trace = [&](bool addRider) {
            physics_fixture f(jobs);
            const auto deck = spawn_platform(f, platform_drive::VELOCITY);
            const auto box = f.spawn_box(
              math::vec3(0.0f, 0.15f, -1.5f), physics::motion_type::DYNAMIC, math::vec3(0.7f, 0.15f, 0.7f)
            );
            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(box)).linearDamping = 0.0f;
            grip(f, deck.entity, 0.16f);
            grip(f, box, 0.36f);
            const auto rider = addRider ? slider(f, 0.36f, math::vec3(0.0f, 0.0f, 1.5f)) : ecs::NULL_ENTITY;
            f.run_steps(15);
            const f32 start = f.position_of(box).x;
            std::array<math::vec3, 30> path = {};
            for (usize i = 0; i < path.size(); ++i) {
                CAPTURE(i);
                step_platform(f, deck, PLATFORM_VELOCITY);
                path[i] = f.position_of(box);
                if (addRider) {
                    const f32 steps = static_cast<f32>(i + 1);
                    const f32 distance = 0.24f * GRAVITY * STEP * STEP * steps * (steps + 1.0f) * 0.5f;
                    const f32 travel = f.position_of(rider).x;
                    CHECK(std::abs(travel - distance) < 0.0002f);
                    // Allow a contact impulse to arrive one step late (at most 2 cm after half a second).
                    CHECK(std::abs(path[i].x - start - travel) < 0.025f);
                }
            }
            CHECK(path.back().x - start > 0.25f);
            CHECK(path.back().x - start < 0.35f);
            return path;
        };
        const auto alone = trace(false);
        const auto shared = trace(true);
        for (usize i = 0; i < alone.size(); ++i) {
            CAPTURE(i);
            CHECK(testing::approx_equal(alone[i], shared[i], 0.0001f));
        }
    }

    TEST_CASE("character_controller - either smooth surface stops pickup and gentle motion is carried in full") {
        for_each_platform_drive([](platform_drive drive) {
            core::jobs::job_system jobs = {};
            physics_fixture f(jobs);
            const auto deck = spawn_platform(f, drive);
            grip(f, deck.entity, 0.0f);
            const auto rider = slider(f, 0.8f);
            f.run_steps(10);
            ride(f, deck, 10);
            CHECK(std::abs(f.position_of(rider).x) < 0.0001f);
            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::physics_material>(rider)).friction = 0.0f;
            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::physics_material>(deck.entity)).friction = 0.8f;
            ride(f, deck, 10);
            CHECK(std::abs(f.position_of(rider).x) < 0.0001f);
            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::physics_material>(rider)).friction = 0.8f;
            const auto before = offset_on(f, rider, deck);
            ride(f, deck, 30, math::vec3(0.1f, 0.0f, 0.0f));
            CHECK(testing::approx_equal(offset_on(f, rider, deck), before, 0.0001f));
            CHECK(f.position_of(rider).x > 0.049f);
        });
    }

    TEST_CASE("character_controller - a stop sheds the acquired speed a friction step at a time") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto deck = spawn_platform(f, platform_drive::VELOCITY);
        grip(f, deck.entity, 0.5f);
        const auto rider = slider(f, 0.5f);
        f.run_steps(10);
        ride(f, deck, 8);
        for (i32 step = 1; step <= 12; ++step) {
            CAPTURE(step);
            const f32 before = f.position_of(rider).x;
            step_platform(f, deck, math::vec3(0.0f));
            const f32 left = static_cast<f32>(std::max(0, 8 - step)) * 0.5f * GRAVITY * STEP;
            CHECK(std::abs((f.position_of(rider).x - before) / STEP - left) < 0.001f);
        }
    }

    TEST_CASE("character_controller - turning ground limits the whole change at the contact point") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto deck = spawn_platform(f, platform_drive::VELOCITY);
        grip(f, deck.entity, 0.5f);
        const auto rider = slider(f, 0.5f, math::vec3(2.0f, 0.0f, 0.0f));
        f.run_steps(10);
        ride(f, deck, 4);
        const f32 limit = 0.5f * GRAVITY * STEP;
        const math::vec3 before = f.position_of(rider);
        const math::vec3 gained(4.0f * limit, 0.0f, 0.0f);
        CONJURE_REQUIRE_OK(f.physics.set_angular_velocity(deck.entity, math::vec3(0.0f, 1.0f, 0.0f)));
        step_platform(f, deck, math::vec3(0.0f));
        const auto velocity = (f.position_of(rider) - before) / STEP;
        const math::vec3 change(velocity.x - gained.x, 0.0f, velocity.z);
        CHECK(std::abs(glm::length(change) - limit) < 0.001f);
        CHECK(change.z < -0.07f);
        CHECK(change.x < -0.005f);
    }

    TEST_CASE("character_controller - Counter Slide responds to walking at 30 60 and 120 steps per second") {
        core::jobs::job_system jobs = {};
        for (const u32 hz : {30u, 60u, 120u}) {
            CAPTURE(hz);
            const f32 dt = 1.0f / static_cast<f32>(hz);
            for (const f32 strength : {0.0f, 0.5f, 1.0f}) {
                CAPTURE(strength);
                physics_fixture f(jobs);
                const auto deck = spawn_platform(f, platform_drive::VELOCITY);
                const auto rider = slider(f, 0.0f);
                CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::character_controller>(rider)).counterSlide = strength;
                f.run_steps(10, dt);
                CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(deck.entity, PLATFORM_VELOCITY));
                f.run_steps(4, dt);
                // Even 1 does nothing at rest on a frictionless surface.
                REQUIRE(std::abs(f.position_of(rider).x) < 0.0001f);
                for (u32 i = 1; i <= hz / 2; ++i) {
                    CAPTURE(i);
                    const f32 before = f.position_of(rider).x;
                    CONJURE_REQUIRE_OK(f.physics.character_move(rider, math::vec3(0.0f, 0.0f, 1.0f)));
                    f.run_step(dt);
                    const f32 drift = 2.0f - (f.position_of(rider).x - before) / dt;
                    // 30 Hz straddles the first quarter. Check both samples and the exact half second.
                    const f32 quarters = 4.0f * static_cast<f32>(i) / static_cast<f32>(hz);
                    CHECK(std::abs(drift - 2.0f * std::pow(1.0f - strength, quarters)) < 0.001f);
                    if (strength == 0.5f && i * 4 == hz) {
                        CHECK(std::abs(drift - 1.0f) < 0.001f);
                    }
                    if (strength == 0.5f && i * 2 == hz) {
                        CHECK(std::abs(drift - 0.5f) < 0.001f);
                    }
                    CHECK(std::abs(controller_of(f, rider).velocity.z - 1.0f) < 0.001f);
                }
            }
        }
    }

    TEST_CASE("character_controller - Counter Slide preserves the part already going the way the rider walks") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto deck = spawn_platform(f, platform_drive::VELOCITY);
        const auto rider = slider(f, 0.0f);
        CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::character_controller>(rider)).counterSlide = 1.0f;
        f.run_steps(10);
        // Relative slide is (-2, 0, -1). Walking along -x cancels only the z part.
        CONJURE_REQUIRE_OK(f.physics.character_move(rider, math::vec3(-1.0f, 0.0f, 0.0f)));
        step_platform(f, deck, math::vec3(2.0f, 0.0f, 1.0f));
        const auto position = f.position_of(rider);
        CHECK(std::abs(position.x + STEP) < 0.0001f);
        CHECK(std::abs(position.z - STEP) < 0.0001f);
        // Now the same drift opposes the walk. The first step gains the whole missing speed.
        CONJURE_REQUIRE_OK(f.physics.character_move(rider, math::vec3(1.0f, 0.0f, 0.0f)));
        step_platform(f, deck, math::vec3(2.0f, 0.0f, 1.0f));
        CHECK(std::abs(f.position_of(rider).x - position.x - 3.0f * STEP) < 0.0001f);
    }

    TEST_CASE("character_controller - a jump keeps only acquired speed and landing resumes limited carry") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto deck = spawn_platform(f, platform_drive::VELOCITY);
        grip(f, deck.entity, 0.5f);
        const auto rider = slider(f, 0.5f);
        f.run_steps(10);
        ride(f, deck, 5);
        REQUIRE(f.physics.character_try_jump(rider, 3.0f));
        step_platform(f, deck, PLATFORM_VELOCITY);
        REQUIRE(controller_of(f, rider).ground == physics::ground_state::IN_AIR);
        const f32 increment = 0.5f * GRAVITY * STEP;
        const f32 takeOff = 6.0f * increment;
        for (u32 i = 0; i < 60 && controller_of(f, rider).ground == physics::ground_state::IN_AIR; ++i) {
            const f32 before = f.position_of(rider).x;
            step_platform(f, deck, -PLATFORM_VELOCITY);
            CHECK(std::abs((f.position_of(rider).x - before) / STEP - takeOff) < 0.001f);
        }
        REQUIRE(controller_of(f, rider).groundEntity == deck.entity);
        const f32 landed = f.position_of(rider).x;
        step_platform(f, deck, -PLATFORM_VELOCITY);
        CHECK(std::abs((f.position_of(rider).x - landed) / STEP - (takeOff - increment)) < 0.001f);
    }

    TEST_CASE("character_controller - dropping through a one way deck takes its limited carry once") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto deck = spawn_platform(f, platform_drive::VELOCITY);
        CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(deck.entity)).oneWay = physics::one_way_face::UP;
        grip(f, deck.entity, 0.5f);
        const auto rider = slider(f, 0.5f);
        f.run_steps(12);
        ride(f, deck, 5);
        REQUIRE(controller_of(f, rider).groundEntity == deck.entity);
        const auto before = f.position_of(rider);
        const f32 gain = 0.5f * GRAVITY * STEP;
        CHECK(std::abs(before.x - 15.0f * gain * STEP) < 0.0001f);
        REQUIRE(f.physics.drop_through(rider, deck.entity));
        step_platform(f, deck, PLATFORM_VELOCITY);
        ride(f, deck, 11, -PLATFORM_VELOCITY);
        const auto fallen = f.position_of(rider);
        CHECK(fallen.y < before.y - 0.1f);
        CHECK(std::abs(fallen.x - before.x - 12.0f * 6.0f * gain * STEP) < 0.001f);
    }

    TEST_CASE("character_controller - disabling a slider removes the capsule and forgets the carry") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto deck = spawn_platform(f, platform_drive::VELOCITY);
        const auto rider = slider(f, 0.5f);
        f.run_steps(10);
        ride(f, deck, 6);
        const auto before = f.position_of(rider);
        REQUIRE(before.x > 0.01f);
        const auto id = f.registry.id_of<physics::character_controller>();
        CONJURE_REQUIRE_OK(f.world.set_component_enabled(rider, id, false));
        ride(f, deck, 10);
        CHECK_FALSE(f.physics.has_body(rider));
        CHECK(f.transform_position(rider) == before);
        CONJURE_REQUIRE_OK(f.world.set_component_enabled(rider, id, true));
        ride(f, deck, 10, math::vec3(0.0f));
        CHECK(controller_of(f, rider).groundEntity == deck.entity);
        CHECK(std::abs(f.position_of(rider).x - before.x) < 0.0001f);
        step_platform(f, deck, PLATFORM_VELOCITY);
        CHECK(std::abs(f.position_of(rider).x - before.x - 0.5f * GRAVITY * STEP * STEP) < 0.0001f);
    }

    TEST_CASE("character_controller - riding can be switched off and back on without rebuilding") {
        for_each_platform_drive([](platform_drive drive) {
            core::jobs::job_system jobs = {};
            physics_fixture f(jobs);
            const auto platform = spawn_platform(f, drive);
            const auto person = f.spawn_character(math::vec3(0.0f));
            f.run_steps(10);
            ride(f, platform, 10);
            const f32 before = f.position_of(person).x;
            REQUIRE(before > 0.25f);
            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::character_controller>(person)).rideMovingGround = false;
            ride(f, platform, 10);
            CHECK(std::abs(f.position_of(person).x - before) < 0.001f);
            CHECK(controller_of(f, person).groundEntity == platform.entity);
            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::character_controller>(person)).rideMovingGround = true;
            step_platform(f, platform, PLATFORM_VELOCITY);
            CHECK(std::abs(f.position_of(person).x - before - 2.0f * STEP) < 0.001f);
        });
    }

    TEST_CASE("character_controller - an explicit jump equal to the lift speed leaves it in either Move order") {
        core::jobs::job_system jobs = {};
        for (const bool moveFirst : {false, true}) {
            CAPTURE(moveFirst);
            physics_fixture f(jobs);
            const auto deck = spawn_platform(f, platform_drive::VELOCITY);
            physics::character_controller settings = {};
            settings.whenLeavingAPlatform = physics::platform_leave::KEEP_ALL_SPEED;
            const auto rider = f.spawn_character(math::vec3(0.0f), settings);
            f.run_steps(10);
            const math::vec3 rise(0.0f, 2.0f, 0.0f);
            ride(f, deck, 5, rise);
            REQUIRE(controller_of(f, rider).velocity.y == doctest::Approx(2.0f));
            const math::vec3 steer(1.0f, -1.0f, 3.0f);
            if (moveFirst) {
                CONJURE_REQUIRE_OK(f.physics.character_move(rider, steer));
            }
            bool accepted = false;
            CONJURE_CHECK_NO_ALLOCATIONS(accepted = f.physics.character_try_jump(rider, 2.0f));
            REQUIRE(accepted);
            CHECK_FALSE(f.physics.character_try_jump(rider, 7.0f));
            if (!moveFirst) {
                CONJURE_REQUIRE_OK(f.physics.character_move(rider, steer));
            }
            CHECK(controller_of(f, rider).velocity.y == doctest::Approx(2.0f));
            step_platform(f, deck, rise);
            const auto &jumped = controller_of(f, rider);
            REQUIRE(jumped.ground == physics::ground_state::IN_AIR);
            CHECK(testing::approx_equal(jumped.velocity, math::vec3(1.0f, 4.0f, 3.0f), 0.001f));
            CHECK_FALSE(f.physics.character_try_jump(rider, 8.0f));
            step_platform(f, deck, rise);
            CHECK(std::abs(controller_of(f, rider).velocity.y - (4.0f - GRAVITY * STEP)) < 0.001f);
            ride(f, deck, 50, rise);
            REQUIRE(controller_of(f, rider).groundEntity == deck.entity);
            CHECK(f.physics.character_try_jump(rider, 2.0f));
        }
    }

    TEST_CASE("character_controller - a requested jump uses the platform motion that starts at take-off") {
        using leave = physics::platform_leave;
        core::jobs::job_system jobs = {};
        for (const auto policy : {leave::KEEP_SIDEWAYS_SPEED, leave::KEEP_ALL_SPEED,
               leave::KEEP_ALL_BUT_DOWNWARD_SPEED, leave::DROP_SPEED}) {
            CAPTURE(static_cast<int>(policy));
            for (const bool rides : {true, false}) {
                CAPTURE(rides);
                for (const f32 lift : {-1.0f, 1.0f}) {
                    CAPTURE(lift);
                    physics_fixture f(jobs);
                    const auto deck = spawn_platform(f, platform_drive::TRANSFORM);
                    physics::character_controller settings = {};
                    settings.whenLeavingAPlatform = policy;
                    settings.rideMovingGround = rides;
                    const auto rider = f.spawn_character(math::vec3(0.0f), settings);
                    f.run_steps(10);
                    const auto start = f.position_of(rider);
                    REQUIRE(f.physics.character_try_jump(rider, 4.0f));
                    step_platform(f, deck, math::vec3(2.0f, lift, 0.0f));
                    const bool keepLift = policy == leave::KEEP_ALL_SPEED
                      || (policy == leave::KEEP_ALL_BUT_DOWNWARD_SPEED && lift > 0.0f);
                    const f32 expected = 4.0f + (rides && keepLift ? lift : 0.0f);
                    CHECK(std::abs(controller_of(f, rider).velocity.y - expected) < 0.001f);
                    CHECK(std::abs(f.position_of(rider).y - start.y - expected * STEP) < 0.001f);
                    step_platform(f, deck, math::vec3(0.0f));
                    const f32 dx = rides && policy != leave::DROP_SPEED ? 4.0f * STEP : 0.0f;
                    CHECK(std::abs(f.position_of(rider).x - start.x - dx) < 0.001f);
                    CHECK(std::abs(controller_of(f, rider).velocity.x) < 0.001f);
                }
            }
        }
    }

    TEST_CASE("character_controller - a jump off a lift that stops takes only the new turning speed") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto deck = spawn_platform(f, platform_drive::VELOCITY);
        physics::character_controller settings = {};
        settings.whenLeavingAPlatform = physics::platform_leave::KEEP_ALL_SPEED;
        const auto rider = f.spawn_character(math::vec3(3.0f, 0.0f, 0.0f), settings);
        f.run_steps(10);
        ride(f, deck, 5, math::vec3(0.0f, 2.0f, 0.0f));
        REQUIRE(controller_of(f, rider).velocity.y == doctest::Approx(2.0f));
        REQUIRE(f.physics.character_try_jump(rider, 2.0f));
        CONJURE_REQUIRE_OK(f.physics.set_angular_velocity(deck.entity, math::vec3(0.0f, 1.0f, 0.0f)));
        step_platform(f, deck, math::vec3(0.0f));
        CHECK(controller_of(f, rider).velocity.y == doctest::Approx(2.0f));
        CHECK(std::abs(f.position_of(rider).z + 3.0f * STEP) < 0.001f);
    }

    TEST_CASE("character_controller - world and lift heights differ only by the lift travel at each step") {
        core::jobs::job_system jobs = {};
        for (const bool keep : {false, true}) {
            CAPTURE(keep);
            physics_fixture f(jobs);
            const auto deck = spawn_platform(f, platform_drive::VELOCITY);
            physics::character_controller settings = {};
            if (keep) {
                settings.whenLeavingAPlatform = physics::platform_leave::KEEP_ALL_SPEED;
            }
            const auto rider = f.spawn_character(math::vec3(0.0f), settings);
            f.run_steps(10);
            const math::vec3 rise(0.0f, 1.0f, 0.0f);
            ride(f, deck, 5, rise);
            const f32 start = f.position_of(rider).y;
            const f32 gap = offset_on(f, rider, deck).y;
            REQUIRE(f.physics.character_try_jump(rider, 4.0f));
            f32 worldPeak = 0.0f;
            f32 deckPeak = 0.0f;
            for (u32 step = 0; step < 34; ++step) {
                step_platform(f, deck, rise);
                worldPeak = std::max(worldPeak, f.position_of(rider).y - start);
                deckPeak = std::max(deckPeak, offset_on(f, rider, deck).y - gap);
            }
            // Gravity first acts one step after take-off. Sum each vertical speed up to the apex.
            const auto height = [](f32 speed) {
                const f32 steps = std::ceil(speed / (GRAVITY * STEP));
                return STEP * steps * (speed - (steps - 1.0f) * STEP * GRAVITY * 0.5f);
            };
            CHECK(std::abs(worldPeak - height(keep ? 5.0f : 4.0f)) < 0.002f);
            CHECK(std::abs(deckPeak - height(keep ? 4.0f : 3.0f)) < 0.002f);
        }
    }

    TEST_CASE("character_controller - a request needs walkable ground and cannot wait for a landing") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        SUBCASE("a pending body and then a fall") {
            const auto floor = f.spawn_ground();
            const auto rider = f.spawn_character(math::vec3(0.0f, 1.0f, 0.0f));
            CHECK_FALSE(f.physics.character_try_jump(floor, 4.0f));
            CHECK_FALSE(f.physics.character_try_jump(rider, 4.0f));
            f.run_step();
            CHECK_FALSE(f.physics.character_try_jump(rider, 4.0f));
            f.run_steps(38);
            REQUIRE(controller_of(f, rider).groundEntity == floor);
            CHECK_FALSE(f.physics.character_try_jump(rider, 0.0f));
            CHECK_FALSE(f.physics.character_try_jump(rider, -1.0f));
            CHECK_FALSE(f.physics.character_try_jump(rider, std::numeric_limits<f32>::infinity()));
            CHECK_FALSE(f.physics.character_try_jump(rider, std::numeric_limits<f32>::quiet_NaN()));
            CHECK(f.physics.character_try_jump(rider, 4.0f));
        }
        SUBCASE("the first step off an edge") {
            const auto deck = spawn_platform(f, platform_drive::VELOCITY);
            const auto rider = f.spawn_character(math::vec3(9.65f, 0.0f, 0.0f));
            f.run_steps(10);
            REQUIRE(controller_of(f, rider).groundEntity == deck.entity);
            for (u32 i = 0; i < 40 && controller_of(f, rider).ground == physics::ground_state::ON_GROUND; ++i) {
                drive(f, rider, math::vec3(4.0f, 0.0f, 0.0f), 1);
            }
            REQUIRE(controller_of(f, rider).ground != physics::ground_state::ON_GROUND);
            CHECK_FALSE(f.physics.character_try_jump(rider, 4.0f));
        }
        SUBCASE("the jump is vertical on a walkable slope") {
            (void)spawn_slope(f, 30.0f);
            const auto rider = f.spawn_character(math::vec3(0.0f, 0.05f, 0.0f));
            drive(f, rider, math::vec3(2.0f, 0.0f, 0.0f), 120);
            REQUIRE(f.physics.character_try_jump(rider, 4.0f));
            CONJURE_REQUIRE_OK(f.physics.character_move(rider, math::vec3(0.0f)));
            f.run_step();
            CHECK(testing::approx_equal(controller_of(f, rider).velocity, math::vec3(0.0f, 4.0f, 0.0f), 0.001f));
        }
        SUBCASE("the same climb on a steep slope") {
            (void)spawn_slope(f, 60.0f);
            const auto rider = f.spawn_character(math::vec3(0.5f, 1.0f, 0.0f));
            drive(f, rider, math::vec3(2.0f, 0.0f, 0.0f), 120);
            REQUIRE(controller_of(f, rider).ground == physics::ground_state::ON_STEEP_GROUND);
            CHECK_FALSE(f.physics.character_try_jump(rider, 4.0f));
        }
    }

    TEST_CASE("character_controller - a request expires with the controller or its support") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto deck = f.spawn_ground();
        const auto rider = f.spawn_character(math::vec3(0.0f));
        f.run_steps(10);
        REQUIRE(f.physics.character_try_jump(rider, 6.0f));
        SUBCASE("disabled and re-enabled before the push") {
            const auto id = f.world.registry().id_of<physics::character_controller>();
            CONJURE_REQUIRE_OK(f.world.set_component_enabled(rider, id, false));
            CHECK_FALSE(f.physics.character_try_jump(rider, 6.0f));
            CONJURE_REQUIRE_OK(f.world.set_component_enabled(rider, id, true));
        }
        SUBCASE("a replacement on the same entity") {
            CONJURE_REQUIRE_OK(f.world.remove<physics::character_controller>(rider));
            CONJURE_REQUIRE_OK(f.world.add<physics::character_controller>(rider));
        }
        SUBCASE("teleport after asking") {
            math::transform pose = {};
            pose.position.x = 3.0f;
            CONJURE_REQUIRE_OK(f.physics.teleport(rider, pose));
        }
        SUBCASE("the ground disappears") {
            CONJURE_REQUIRE_OK(f.world.destroy_entity(deck));
        }
        f.run_steps(3);
        CHECK(f.position_of(rider).y < 0.05f);
        CHECK(controller_of(f, rider).velocity.y < 0.01f);
    }

    TEST_CASE("character_controller - a drop through a shelf cancels a jump in the same step") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto deck = f.spawn_ground();
        CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(deck)).oneWay = physics::one_way_face::UP;
        const auto rider = f.spawn_character(math::vec3(0.0f));
        f.run_steps(20);
        REQUIRE(f.physics.character_try_jump(rider, 6.0f));
        REQUIRE(f.physics.drop_through(rider, deck));
        f.run_steps(12);
        CHECK(f.position_of(rider).y < -0.05f);
    }

    TEST_CASE("character_controller - the sweep still stops a requested jump at a low ceiling") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        (void)f.spawn_ground();
        const auto rider = f.spawn_character(math::vec3(0.0f));
        const f32 height = controller_of(f, rider).height;
        (void)f.spawn_box(
          math::vec3(0.0f, height + 0.3f, 0.0f),
          physics::motion_type::STATIC,
          math::vec3(2.0f, 0.1f, 2.0f)
        );
        f.run_steps(10);
        const f32 start = f.position_of(rider).y;
        REQUIRE(f.physics.character_try_jump(rider, 6.0f));
        f32 peak = start;
        for (u32 step = 0; step < 70; ++step) {
            f.run_step();
            peak = std::max(peak, f.position_of(rider).y);
        }
        CHECK(peak > start + 0.05f);
        CHECK(peak <= 0.21f);
        CHECK(controller_of(f, rider).ground == physics::ground_state::ON_GROUND);
    }

    TEST_CASE("character_controller - jumping inherits the selected parts of a moving lift's speed once") {
        using policy = physics::platform_leave;
        for (const f32 lift : {1.0f, -1.0f}) {
            for (const auto choice : {policy::KEEP_SIDEWAYS_SPEED, policy::KEEP_ALL_SPEED,
                   policy::KEEP_ALL_BUT_DOWNWARD_SPEED, policy::DROP_SPEED}) {
                CAPTURE(lift);
                CAPTURE(static_cast<int>(choice));
                core::jobs::job_system jobs = {};
                physics_fixture f(jobs);
                const auto platform = spawn_platform(f, platform_drive::VELOCITY);
                physics::character_controller settings = {};
                settings.whenLeavingAPlatform = choice;
                const auto person = f.spawn_character(math::vec3(0.0f), settings);
                f.run_steps(10);
                const math::vec3 motion(2.0f, lift, 0.0f);
                ride(f, platform, 10, motion);
                REQUIRE(controller_of(f, person).groundEntity == platform.entity);
                const auto start = f.position_of(person);
                CONJURE_REQUIRE_OK(f.physics.character_move(person, math::vec3(0.0f, 5.0f, 0.0f)));
                step_platform(f, platform, motion);
                REQUIRE(controller_of(f, person).ground == physics::ground_state::IN_AIR);
                const bool all = choice == policy::KEEP_ALL_SPEED;
                const bool rising = choice == policy::KEEP_ALL_BUT_DOWNWARD_SPEED && lift > 0.0f;
                const f32 expected = 5.0f + (all || rising ? lift : 0.0f);
                CHECK(std::abs(controller_of(f, person).velocity.y - expected) < 0.001f);
                step_platform(f, platform, math::vec3(0.0f));
                CHECK(std::abs(controller_of(f, person).velocity.y - expected + GRAVITY * STEP) < 0.001f);
                const f32 x = choice == policy::DROP_SPEED ? 0.0f : 4.0f * STEP;
                CHECK(std::abs(f.position_of(person).x - start.x - x) < 0.001f);
            }
        }
    }

    TEST_CASE("character_controller - a normal walk over the rounded edge keeps the selected speed") {
        using policy = physics::platform_leave;
        core::jobs::job_system jobs = {};
        for (const f32 speed : {2.0f, 4.0f}) {
            for (const f32 lift : {0.0f, -1.0f}) {
                for (const auto choice : {policy::KEEP_ALL_SPEED, policy::KEEP_ALL_BUT_DOWNWARD_SPEED,
                       policy::DROP_SPEED}) {
                    CAPTURE(speed);
                    CAPTURE(lift);
                    CAPTURE(static_cast<int>(choice));
                    bool sawEdge = false;
                    for (const f32 x : {9.65f, 9.68f, 9.72f}) {
                        CAPTURE(x);
                        physics_fixture f(jobs);
                        const auto moving = spawn_platform(f, platform_drive::VELOCITY);
                        const math::vec3 motion(0.0f, lift, 2.0f);
                        physics::character_controller settings = {};
                        settings.whenLeavingAPlatform = choice;
                        const auto person = f.spawn_character(math::vec3(x, 0.0f, 0.0f), settings);
                        f.run_steps(10);
                        ride(f, moving, 5, motion);
                        REQUIRE(controller_of(f, person).ground == physics::ground_state::ON_GROUND);
                        CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::character_controller>(person)).velocity.x = speed;
                        for (u32 step = 0; step < 40; ++step) {
                            step_platform(f, moving, motion);
                            if (controller_of(f, person).ground != physics::ground_state::ON_GROUND) {
                                break;
                            }
                        }
                        const auto &leaving = controller_of(f, person);
                        REQUIRE(leaving.ground != physics::ground_state::ON_GROUND);
                        sawEdge = sawEdge || leaving.ground == physics::ground_state::ON_STEEP_GROUND
                          || leaving.ground == physics::ground_state::NOT_SUPPORTED;
                        const f32 expected = choice == policy::KEEP_ALL_SPEED ? lift : 0.0f;
                        CHECK(std::abs(leaving.velocity.y - expected) < 0.001f);
                        const f32 before = f.position_of(person).z;
                        ride(f, moving, 12, motion);
                        REQUIRE(controller_of(f, person).ground == physics::ground_state::IN_AIR);
                        const f32 sideways = choice == policy::DROP_SPEED ? 0.0f : 24.0f * STEP;
                        CHECK(std::abs(f.position_of(person).z - before - sideways) < 0.005f);
                    }
                    CHECK(sawEdge);
                }
            }
        }
    }

    TEST_CASE("character_controller - keeping the platform's speed ends on another body's slope") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto platform = spawn_platform(f, platform_drive::TRANSFORM);
        physics::character_controller settings = {};
        settings.whenLeavingAPlatform = physics::platform_leave::KEEP_ALL_SPEED;
        const auto person = f.spawn_character(math::vec3(0.0f), settings);
        f.run_steps(10);
        const math::vec3 velocity(2.0f, 0.0f, 1.0f);
        ride(f, platform, 10, velocity);
        const auto slope = spawn_slope(f, 60.0f);
        CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::local_transform>(slope)).position.x +=
          f.position_of(person).x + 1.0f;
        CONJURE_REQUIRE_OK(f.physics.character_move(person, math::vec3(0.0f, 5.0f, 0.0f)));
        u32 touches = 0;
        for (u32 step = 0; step < 90; ++step) {
            const auto &before = controller_of(f, person);
            const bool onSlope =
              before.groundEntity == slope && before.ground == physics::ground_state::ON_STEEP_GROUND;
            const f32 at = f.position_of(person).z;
            step_platform(f, platform, velocity);
            if (onSlope) {
                ++touches;
                CHECK(std::abs(f.position_of(person).z - at) < 0.001f);
            }
        }
        CHECK(touches > 0);
    }

    TEST_CASE("character_controller - feeding the lift speed back through Move never starts a jump") {
        using policy = physics::platform_leave;
        core::jobs::job_system jobs = {};
        for (const auto choice : {policy::KEEP_SIDEWAYS_SPEED, policy::KEEP_ALL_SPEED,
               policy::KEEP_ALL_BUT_DOWNWARD_SPEED, policy::DROP_SPEED}) {
            CAPTURE(static_cast<int>(choice));
            physics_fixture f(jobs);
            const auto lift = spawn_platform(f, platform_drive::VELOCITY);
            physics::character_controller settings = {};
            settings.whenLeavingAPlatform = choice;
            const auto person = f.spawn_character(math::vec3(0.0f), settings);
            f.run_steps(10);
            const math::vec3 speed(1.0f, 2.0f, 0.0f);
            ride(f, lift, 5, speed);
            const auto before = offset_on(f, person, lift);
            for (u32 step = 0; step < 30; ++step) {
                const auto velocity = controller_of(f, person).velocity;
                REQUIRE(velocity.y == doctest::Approx(2.0f));
                CONJURE_REQUIRE_OK(f.physics.character_move(person, velocity));
                step_platform(f, lift, speed);
                CHECK(controller_of(f, person).groundEntity == lift.entity);
            }
            CHECK(testing::approx_equal(offset_on(f, person, lift), before, 0.002f));
        }
    }

    TEST_CASE("character_controller - Drop Speed stops with a rising lift instead of hopping") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto lift = spawn_platform(f, platform_drive::VELOCITY);
        physics::character_controller settings = {};
        settings.whenLeavingAPlatform = physics::platform_leave::DROP_SPEED;
        const auto person = f.spawn_character(math::vec3(0.0f), settings);
        f.run_steps(10);
        ride(f, lift, 10, math::vec3(0.0f, 2.0f, 0.0f));
        REQUIRE(controller_of(f, person).velocity.y == doctest::Approx(2.0f));
        const f32 start = f.position_of(person).y;
        for (u32 step = 0; step < 30; ++step) {
            step_platform(f, lift, math::vec3(0.0f));
            CHECK(controller_of(f, person).groundEntity == lift.entity);
            CHECK(std::abs(controller_of(f, person).velocity.y) < 0.001f);
            CHECK(std::abs(f.position_of(person).y - start) < 0.005f);
        }
    }

    TEST_CASE("moving_platform - dropping lift speed after the sweep does not brake a loose head load") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto lift = spawn_platform(f, platform_drive::VELOCITY);
        physics::character_controller settings = {};
        settings.whenLeavingAPlatform = physics::platform_leave::DROP_SPEED;
        const auto person = f.spawn_character(math::vec3(9.9f, 0.0f, 0.0f), settings);
        CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(person));
        const auto crate = f.spawn_box(math::vec3(9.9f, settings.height + settings.padding + 0.55f, 0.0f));
        physics::physics_material ice = {};
        ice.friction = 0.0f;
        CONJURE_REQUIRE_OK(f.world.add<physics::physics_material>(crate, ice));
        f.run_steps(120);
        REQUIRE(still_on_head(f, {person, crate, 0.5f}));
        REQUIRE(controller_of(f, person).groundEntity == lift.entity);
        // Cross the entire lip as the lift starts down. The rider drops that speed after the sweep,
        // but the box on its head took the full movement before it left.
        CONJURE_REQUIRE_OK(f.physics.character_move(person, math::vec3(60.0f, 0.0f, 0.0f)));
        const math::vec3 descent(0.0f, -2.0f, 0.0f);
        const f32 start = f.position_of(person).y;
        step_platform(f, lift, descent);
        if (controller_of(f, person).ground == physics::ground_state::ON_GROUND) {
            step_platform(f, lift, descent);
        }
        REQUIRE(controller_of(f, person).ground == physics::ground_state::IN_AIR);
        REQUIRE(f.position_of(person).y < start - 1.9f * STEP);
        CHECK(std::abs(controller_of(f, person).velocity.y) < 0.001f);
        const auto &box = CONJURE_REQUIRE_NOT_NULL(f.world.get<const physics::rigid_body>(crate));
        CHECK(box.linearVelocity.y < -1.9f);
    }

    TEST_CASE("character_controller - stepping off a descending lift keeps the descent only on request") {
        using policy = physics::platform_leave;
        for (const auto choice : {policy::KEEP_ALL_SPEED, policy::KEEP_ALL_BUT_DOWNWARD_SPEED, policy::DROP_SPEED}) {
            CAPTURE(static_cast<int>(choice));
            core::jobs::job_system jobs = {};
            physics_fixture f(jobs);
            const auto platform = spawn_platform(f, platform_drive::VELOCITY);
            physics::character_controller settings = {};
            settings.whenLeavingAPlatform = choice;
            const auto person = f.spawn_character(math::vec3(9.9f, 0.0f, 0.0f), settings);
            f.run_steps(10);
            REQUIRE(controller_of(f, person).groundEntity == platform.entity);
            // Cross the entire rounded edge in one step to leave directly into air.
            CONJURE_REQUIRE_OK(f.physics.character_move(person, math::vec3(60.0f, 0.0f, 0.0f)));
            step_platform(f, platform, math::vec3(0.0f, -1.0f, 2.0f));
            if (controller_of(f, person).ground == physics::ground_state::ON_GROUND) {
                // A sweep can still report the contact held at the start of that step.
                step_platform(f, platform, math::vec3(0.0f, -1.0f, 2.0f));
            }
            REQUIRE(controller_of(f, person).ground == physics::ground_state::IN_AIR);
            const f32 expected = choice == policy::KEEP_ALL_SPEED ? -1.0f : 0.0f;
            CHECK(std::abs(controller_of(f, person).velocity.y - expected) < 0.001f);
            const f32 atEdge = f.position_of(person).z;
            f.run_step();
            const f32 side = choice == policy::DROP_SPEED ? 0.0f : 2.0f * STEP;
            CHECK(std::abs(f.position_of(person).z - atEdge - side) < 0.001f);
        }
    }

    TEST_CASE("character_controller - layout and defaults") {
        static_assert(sizeof(physics::character_controller) == 72);
        static_assert(std::is_trivially_copyable_v<physics::character_controller>);
        static_assert(offsetof(physics::character_controller, velocity) == 32);
        static_assert(offsetof(physics::character_controller, slideOnMovingGround) == 45);
        static_assert(offsetof(physics::character_controller, groundEntity) == 60);
        static_assert(offsetof(physics::character_controller, counterSlide) == 68);
        const physics::character_controller controller = {};
        CHECK(controller.radius == 0.3f);
        CHECK(controller.height == 1.8f);
        CHECK_FALSE(controller.slideOnMovingGround);
        CHECK(controller.counterSlide == 0.5f);
        CHECK(controller.ground == physics::ground_state::IN_AIR);
        CHECK(has_flag(controller.flags, physics::character_flags::APPLY_GRAVITY));
        CHECK(has_flag(controller.flags, physics::character_flags::WALK_STAIRS));
        CHECK(has_flag(controller.flags, physics::character_flags::STICK_TO_FLOOR));
        CHECK(has_flag(controller.flags, physics::character_flags::WALK_UNDER_OBJECTS));
        CHECK(controller.groundEntity.is_null());
        CHECK(to_underlying(physics::character_flags::APPLY_GRAVITY) == 4);
        CHECK(to_underlying(physics::character_flags::WALK_UNDER_OBJECTS) == 8);
    }

    TEST_CASE("character_controller - the slope limit is reflected as an angle in radians, the capsule has no unit") {
        const core::reflect::type_info info = core::reflect::describe_struct<physics::character_controller>();
        CHECK(info.find_field("maxSlopeAngleDegrees") == nullptr);
        const core::reflect::field_info *slope = info.find_field("maxSlopeAngleRadians");
        REQUIRE(slope != nullptr);
        CHECK(slope->attributes.unit == core::reflect::field_unit::RADIANS);
        CHECK(slope->attributes.min == doctest::Approx(0.0));
        CHECK(slope->attributes.max == doctest::Approx(std::numbers::pi / 2.0));
        CHECK(physics::character_controller{}.maxSlopeAngleRadians == doctest::Approx(0.7853982));
        for (const core::reflect::field_info &field : info.fields) {
            if (field.name == "maxSlopeAngleRadians") {
                continue;
            }
            CAPTURE(field.name);
            CHECK(field.attributes.unit == core::reflect::field_unit::NONE);
        }
        CHECK(core::reflect::validate_layout(info).has_value());
    }

    TEST_CASE("character_controller - walks up a 30 degree slope and reports ON_GROUND on it") {
        for_each_job_mode([](core::jobs::job_system &jobs) {
            physics_fixture fixture(jobs);
            const ecs::entity slope = spawn_slope(fixture, 30.0f);
            const ecs::entity character = fixture.spawn_character(math::vec3(0.0f, 0.05f, 0.0f));
            drive(fixture, character, math::vec3(2.0f, 0.0f, 0.0f), 120);
            REQUIRE(fixture.physics.has_body(character));
            const physics::character_controller *controller =
              fixture.world.get<physics::character_controller>(character);
            REQUIRE(controller != nullptr);
            CHECK(controller->ground == physics::ground_state::ON_GROUND);
            CHECK(controller->groundEntity == slope);
            CHECK(controller->groundNormal.y > 0.8f);
            CHECK(fixture.physics.character_ground(character) == physics::ground_state::ON_GROUND);
            const math::vec3 position = fixture.position_of(character);
            CHECK(position.x > 1.5f);
            // Up the slope: y follows x * tan(30).
            CHECK(position.y == doctest::Approx(position.x * std::tan(math::radians(30.0f))).epsilon(0.15));
            CHECK(fixture.transform_position(character) == position);
        });
    }

    TEST_CASE("character_controller - a 60 degree slope with maxSlopeAngle 45 is ON_STEEP_GROUND and not climbed") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        (void)spawn_slope(fixture, 60.0f);
        const ecs::entity character = fixture.spawn_character(math::vec3(0.5f, 1.0f, 0.0f));
        drive(fixture, character, math::vec3(2.0f, 0.0f, 0.0f), 120);
        const physics::character_controller *controller = fixture.world.get<physics::character_controller>(character);
        REQUIRE(controller != nullptr);
        CHECK(controller->ground == physics::ground_state::ON_STEEP_GROUND);
        // The character slid down or stayed; it never climbed above its start.
        CHECK(fixture.position_of(character).y < 1.0f + 0.05f);
        CHECK(fixture.position_of(character).x < 1.0f);
    }

    TEST_CASE("character_controller - maxSlopeAngleRadians is radians: a 70 degree limit walks a 60 degree slope") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        const ecs::entity slope = spawn_slope(fixture, 60.0f);
        physics::character_controller settings = {};
        settings.maxSlopeAngleRadians = math::radians(70.0f);
        const ecs::entity character = fixture.spawn_character(math::vec3(0.0f, 0.05f, 0.0f), settings);
        drive(fixture, character, math::vec3(0.5f, 0.0f, 0.0f), 30);
        CHECK(controller_of(fixture, character).ground == physics::ground_state::ON_GROUND);
        CHECK(controller_of(fixture, character).groundEntity == slope);
    }

    TEST_CASE("character_controller - an old scene file's maxSlopeAngleDegrees loads as maxSlopeAngleRadians") {
        ecs::component_registry registry = {};
        register_physics_test_components(registry);
        const core::json::document file = old_file(scene::SCENE_FORMAT_NAME);
        const core::result<scene::scene_document> document =
          scene::scene_serializer::parse_document(file.root(), registry);
        CONJURE_REQUIRE_OK(document);
        const ecs::entity_archive &archive = *document.value().archive;
        REQUIRE(archive.entity_count() == 3);
        CHECK(controller_in(archive, 0).maxSlopeAngleRadians == doctest::Approx(radians_of(30.0)).epsilon(1.0e-6));
        CHECK(controller_in(archive, 0).radius == 0.5f);
        CHECK(std::isinf(controller_in(archive, 1).maxSlopeAngleRadians));
        CHECK(controller_in(archive, 1).maxSlopeAngleRadians > 0.0f);
        // The current name wins over the old one.
        CHECK(controller_in(archive, 2).maxSlopeAngleRadians == 0.25f);

        // Written back, only the current name remains.
        core::json::writer out = {};
        CONJURE_REQUIRE_OK(scene::scene_serializer::write_document(document.value(), out));
        const std::string written = out.finish();
        CHECK(written.find("maxSlopeAngleRadians") != std::string::npos);
        CHECK(written.find("maxSlopeAngleDegrees") == std::string::npos);
    }

    TEST_CASE("character_controller - an old prefab file's maxSlopeAngleDegrees loads as maxSlopeAngleRadians") {
        ecs::component_registry registry = {};
        register_physics_test_components(registry);
        // A prefab has a single root: keep the first entity only.
        core::json::document file = old_file(scene::PREFAB_FORMAT_NAME);
        core::json::document entities = core::json::document::array();
        entities.push_back(file.root()["archive"]["entities"][0]);
        REQUIRE(file.set_pointer("/archive/entities", entities));
        const core::result<scene::prefab_document> document =
          scene::scene_serializer::parse_prefab(file.root(), registry);
        CONJURE_REQUIRE_OK(document);
        CHECK(
          controller_in(*document.value().archive, 0).maxSlopeAngleRadians
          == doctest::Approx(radians_of(30.0)).epsilon(1.0e-6)
        );
    }

    TEST_CASE("character_controller - maxSlopeAngleRadians round trips through a scene file") {
        ecs::component_registry registry = {};
        register_physics_test_components(registry);
        ecs::world world(registry);
        const core::result<ecs::entity> created = world.create_entity();
        CONJURE_REQUIRE_OK(created);
        physics::character_controller authored = {};
        authored.maxSlopeAngleRadians = 0.5f;
        CONJURE_REQUIRE_OK(world.add<physics::character_controller>(created.value(), authored));
        const std::vector<ecs::entity> entities = {created.value()};
        core::result<ecs::entity_archive> captured = ecs::entity_archive::capture(world, entities);
        CONJURE_REQUIRE_OK(captured);
        scene::scene_document document = {};
        document.archive = std::make_shared<const ecs::entity_archive>(std::move(captured.value()));
        core::json::writer out = {};
        CONJURE_REQUIRE_OK(scene::scene_serializer::write_document(document, out));
        const std::string written = out.finish();
        CHECK(written.find(R"("maxSlopeAngleRadians":0.5)") != std::string::npos);

        const core::result<core::json::document> parsed = core::json::document::parse(written);
        REQUIRE(parsed.has_value());
        const core::result<scene::scene_document> reread =
          scene::scene_serializer::parse_document(parsed.value().root(), registry);
        CONJURE_REQUIRE_OK(reread);
        CHECK(controller_in(*reread.value().archive, 0).maxSlopeAngleRadians == 0.5f);
    }

    TEST_CASE("character_controller - walking into a wall stops within padding plus a centimetre") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        (void)fixture.spawn_ground();
        (void)fixture.spawn_box(
          math::vec3(3.0f, 1.0f, 0.0f),
          physics::motion_type::STATIC,
          math::vec3(0.5f, 1.0f, 5.0f)
        );
        physics::character_controller settings = {};
        const ecs::entity character = fixture.spawn_character(math::vec3(0.0f, 0.0f, 0.0f), settings);
        drive(fixture, character, math::vec3(3.0f, 0.0f, 0.0f), 180);
        const f32 wallFace = 2.5f;
        const f32 frontX = fixture.position_of(character).x + settings.radius;
        CHECK(frontX <= wallFace + 0.001f);
        CHECK(frontX >= wallFace - settings.padding - 0.01f);
        const physics::character_controller *controller = fixture.world.get<physics::character_controller>(character);
        REQUIRE(controller != nullptr);
        CHECK(controller->ground == physics::ground_state::ON_GROUND);
        // Blocked for good: the last ten steps did not move it.
        const f32 blockedX = fixture.position_of(character).x;
        drive(fixture, character, math::vec3(3.0f, 0.0f, 0.0f), 10);
        CHECK(std::abs(fixture.position_of(character).x - blockedX) < 0.001f);
    }

    TEST_CASE("character_controller - steps onto a 0.3 m stair and is blocked by a 0.5 m one") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        (void)fixture.spawn_ground();
        // Stairs from x = 3 to x = 9 (0.3 m) and from x = 13 to x = 19 (0.5 m): long enough that three
        // seconds at 2 m/s end on top of the low one.
        (void)fixture.spawn_box(
          math::vec3(6.0f, 0.15f, 0.0f),
          physics::motion_type::STATIC,
          math::vec3(3.0f, 0.15f, 5.0f)
        );
        (void)fixture.spawn_box(
          math::vec3(16.0f, 0.25f, 0.0f),
          physics::motion_type::STATIC,
          math::vec3(3.0f, 0.25f, 5.0f)
        );
        physics::character_controller settings = {};
        settings.stepHeight = 0.4f;
        const ecs::entity low = fixture.spawn_character(math::vec3(0.0f, 0.0f, 0.0f), settings);
        const ecs::entity high = fixture.spawn_character(math::vec3(10.0f, 0.0f, 0.0f), settings);
        for (u32 step = 0; step < 180; ++step) {
            physics::character_controller *lowController = fixture.world.get<physics::character_controller>(low);
            physics::character_controller *highController = fixture.world.get<physics::character_controller>(high);
            REQUIRE(lowController != nullptr);
            REQUIRE(highController != nullptr);
            lowController->velocity.x = 2.0f;
            highController->velocity.x = 2.0f;
            fixture.run_step();
        }
        CHECK(fixture.position_of(low).y == doctest::Approx(0.3f).epsilon(0.05));
        CHECK(fixture.position_of(low).x > 3.5f);
        CHECK(fixture.position_of(high).y < 0.05f);
        CHECK(fixture.position_of(high).x < 13.0f);
    }

    TEST_CASE("character_controller - APPLY_GRAVITY falls off a ledge and lands") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        (void)fixture.spawn_ground();
        (void)fixture.spawn_box(
          math::vec3(0.0f, 1.0f, 0.0f),
          physics::motion_type::STATIC,
          math::vec3(1.0f, 1.0f, 5.0f)
        );
        const ecs::entity character = fixture.spawn_character(math::vec3(0.0f, 2.0f, 0.0f));
        bool wasInAir = false;
        for (u32 step = 0; step < 240; ++step) {
            physics::character_controller *controller = fixture.world.get<physics::character_controller>(character);
            REQUIRE(controller != nullptr);
            controller->velocity.x = 3.0f;
            fixture.run_step();
            controller = fixture.world.get<physics::character_controller>(character);
            REQUIRE(controller != nullptr);
            if (controller->ground == physics::ground_state::IN_AIR) {
                wasInAir = true;
            }
        }
        CHECK(wasInAir);
        const physics::character_controller *controller = fixture.world.get<physics::character_controller>(character);
        REQUIRE(controller != nullptr);
        CHECK(controller->ground == physics::ground_state::ON_GROUND);
        CHECK(fixture.position_of(character).y == doctest::Approx(0.0f).epsilon(0.05));
        CHECK(fixture.position_of(character).x > 2.0f);
    }

    TEST_CASE("moving_platform - stepping down never fires the crate on a character's head at the ground") {
        for (const f32 mass : {1.0f, 40.0f}) {
            CAPTURE(mass);
            core::jobs::job_system jobs = {};
            physics_fixture f(jobs);
            (void) f.spawn_ground();
            const auto tread = f.spawn_box(
              math::vec3(0.0f, 0.15f, 0.0f), physics::motion_type::STATIC, math::vec3(1.0f, 0.15f, 2.0f)
            );
            const auto person = f.spawn_character(math::vec3(0.0f, 0.3f, 0.0f));
            CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(person));
            const auto crate = f.spawn_box(math::vec3(0.0f, 2.67f, 0.0f));
            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(crate)).mass = mass;
            f.run_steps(120);
            REQUIRE(still_on_head(f, {person, crate, 0.5f}));
            REQUIRE(controller_of(f, person).groundEntity == tread);
            // Retracting the tread makes Stick to Floor take the whole step down in one sweep.
            CONJURE_REQUIRE_OK(f.world.destroy_entity(tread));
            f.run_step();
            REQUIRE(f.position_of(person).y < 0.05f);
            const auto &box = CONJURE_REQUIRE_NOT_NULL(f.world.get<const physics::rigid_body>(crate));
            CHECK(std::abs(box.linearVelocity.y) < 0.5f);
        }
    }

    TEST_CASE("moving_platform - a shallow step up does not launch a head load") {
        for (const f32 mass : {1.0f, 40.0f}) {
            CAPTURE(mass);
            const auto fastest = [&](bool carries) {
                core::jobs::job_system jobs = {};
                physics_fixture f(jobs);
                const auto load = rest_on_head(f, 0.5f, mass);
                if (carries) {
                    CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(load.character));
                }
                // Low enough to walk up on the rounded toe. A full stair sweep into the load is blocked (#359).
                (void) f.spawn_box(
                  math::vec3(1.4f, 0.02f, 0.0f), physics::motion_type::STATIC, math::vec3(1.0f, 0.02f, 2.0f)
                );
                const f32 start = f.position_of(load.character).y;
                f32 fast = 0.0f;
                for (u32 tick = 0; tick < 30; ++tick) {
                    drive(f, load.character, math::vec3(2.0f, 0.0f, 0.0f), 1);
                    const auto &box = CONJURE_REQUIRE_NOT_NULL(f.world.get<const physics::rigid_body>(load.crate));
                    fast = std::max(fast, box.linearVelocity.y);
                }
                CHECK(f.position_of(load.character).y > start + 0.03f);
                return fast;
            };
            const f32 plain = fastest(false);
            const f32 carried = fastest(true);
            MESSAGE("without " << plain << ", with " << carried);
            CHECK(carried < 0.8f);
            CHECK(carried <= plain + 0.05f);
        }
    }

    TEST_CASE("moving_platform - enabling mid-walk never gives the head load the walker's speed twice") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto load = rest_on_head(f, 0.5f);
        const auto id = f.registry.id_of<physics::moving_platform>();
        bool toggle = false;
        SUBCASE("add while walking") {}
        SUBCASE("switch on while walking") {
            toggle = true;
            CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(load.character));
            CONJURE_REQUIRE_OK(f.world.set_component_enabled(load.character, id, false));
        }
        physics::physics_material ice = {};
        ice.friction = 0.0f;
        CONJURE_REQUIRE_OK(f.world.add<physics::physics_material>(load.crate, ice));
        CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(load.crate)).linearDamping = 0.0f;
        const auto speed = [&]() {
            return CONJURE_REQUIRE_NOT_NULL(f.world.get<const physics::rigid_body>(load.crate)).linearVelocity.x;
        };
        const math::vec3 walk(2.0f, 0.0f, 0.0f);
        CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(load.crate, walk));
        drive(f, load.character, walk, 5);
        REQUIRE(still_on_head(f, load));
        REQUIRE(std::abs(speed() - 2.0f) < 0.01f);
        if (toggle) {
            CONJURE_REQUIRE_OK(f.world.set_component_enabled(load.character, id, true));
        } else {
            CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(load.character));
        }
        drive(f, load.character, walk, 1);
        CHECK(std::abs(speed() - 2.0f) < 0.01f);
        drive(f, load.character, math::vec3(3.0f, 0.0f, 0.0f), 1);
        CHECK(std::abs(speed() - 3.0f) < 0.01f);
        CHECK(still_on_head(f, load));
    }

    TEST_CASE("moving_platform - enabling at rest lends the very first walking step") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto load = rest_on_head(f, 0.5f);
        physics::physics_material ice = {};
        ice.friction = 0.0f;
        CONJURE_REQUIRE_OK(f.world.add<physics::physics_material>(load.crate, ice));
        CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(load.character));
        drive(f, load.character, math::vec3(2.0f, 0.0f, 0.0f), 1);
        const auto &box = CONJURE_REQUIRE_NOT_NULL(f.world.get<const physics::rigid_body>(load.crate));
        CHECK(std::abs(box.linearVelocity.x - 2.0f) < 0.01f);
        CHECK(still_on_head(f, load));
    }

    TEST_CASE("moving_platform - the contact under a centred load stays centred during the solve") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto load = rest_on_head(f, 0.5f);
        CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(load.character));
        CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(load.crate)).linearDamping = 0.0f;
        f.run_step();
        // Friction stays on. A second surface speed would spin the box even with the contact centred.
        drive(f, load.character, math::vec3(4.0f, 0.0f, 0.0f), 1);
        const auto &box = CONJURE_REQUIRE_NOT_NULL(f.world.get<const physics::rigid_body>(load.crate));
        CHECK(std::abs(box.linearVelocity.x - 4.0f) < 0.01f);
        CHECK(std::abs(box.angularVelocity.z) < 0.01f);
        // body_pose returns the virtual character. The ray checks the separate solid capsule.
        const auto checkCapsule = [&]() {
            math::ray ray = {};
            ray.origin = f.position_of(load.character) + math::vec3(2.0f, 0.9f, 0.0f);
            ray.direction = math::vec3(-1.0f, 0.0f, 0.0f);
            const auto hit = f.physics.raycast(ray, 3.0f);
            REQUIRE(hit.has_value());
            CHECK(hit->entity == load.character);
            CHECK(std::abs(hit->distance - (2.0f - controller_of(f, load.character).radius)) < 0.001f);
        };
        checkCapsule();
        // The next solve has no assist. No velocity from the previous one may survive on the inner body.
        CONJURE_REQUIRE_OK(f.world.remove<physics::moving_platform>(load.character));
        drive(f, load.character, math::vec3(0.0f), 1);
        checkCapsule();
    }

    TEST_CASE("moving_platform - a walking character lends its actual speed to a crate on its head") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto load = rest_on_head(f, 0.5f);
        CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(load.character));
        physics::physics_material ice = {};
        ice.friction = 0.0f;
        CONJURE_REQUIRE_OK(f.world.add<physics::physics_material>(load.crate, ice));
        CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(load.crate)).linearDamping = 0.0f;
        f.run_step();
        const f32 start = f.position_of(load.character).x;
        drive(f, load.character, math::vec3(4.0f, 0.0f, 0.0f), 60);
        CHECK(std::abs(f.position_of(load.character).x - start - 4.0f) < 0.08f);
        CHECK(std::abs(f.position_of(load.crate).x - f.position_of(load.character).x) < 0.08f);
        CHECK(still_on_head(f, load));
    }

    TEST_CASE("regression - #359 a fast start leaves a light crate behind without blocking the character") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        f32 half = 0.5f;
        SUBCASE("1 m crate") {}
        SUBCASE("0.4 m crate") {
            half = 0.2f;
        }
        const head_load load = rest_on_head(fixture, half);
        const f32 start = fixture.position_of(load.character).x;
        drive(fixture, load.character, math::vec3(4.0f, 0.0f, 0.0f), 60);
        CHECK(std::abs(fixture.position_of(load.character).x - start - 4.0f) <= 0.08f);
        drive(fixture, load.character, math::vec3(0.0f), 1);
        check_on_floor(fixture, load);
    }

    TEST_CASE("regression - #359 a tall crate tips off the round head once the character walks") {
        for_each_job_mode([](core::jobs::job_system &jobs) {
            physics_fixture fixture(jobs);
            // The crate stands on one point of the round head: friction there moves its bottom, not its centre.
            f32 topSpeed = 4.0f;
            f32 acceleration = 2.0f;
            bool crateFirst = false;
            SUBCASE("a normal walk with the character created first") {}
            SUBCASE("a normal walk with the crate created first") {
                crateFirst = true;
            }
            SUBCASE("a very slow walk") {
                topSpeed = 0.5f;
                acceleration = 0.25f;
            }
            const head_load load = rest_on_head(fixture, 0.5f, 1.0f, crateFirst);
            const f32 start = fixture.position_of(load.character).x;
            f32 expected = 0.0f;
            for (u32 step = 1; step <= 360; ++step) {
                CAPTURE(step);
                const f32 speed = std::min(topSpeed, acceleration * STEP * static_cast<f32>(step));
                expected += speed * STEP;
                drive(fixture, load.character, math::vec3(speed, 0.0f, 0.0f), 1);
            }
            // A crate that falls in front of it is pushed along, which costs a slow walker a little way.
            CHECK(fixture.position_of(load.character).x - start > 0.9f * expected);
            check_on_floor(fixture, load);
        });
    }

    TEST_CASE("regression - #359 friction alone keeps a low crate on the head through a slow walk") {
        for_each_job_mode([](core::jobs::job_system &jobs) {
            physics_fixture fixture(jobs);
            // Its centre lies closer to the contact than the centre of the round head does, so it rocks back.
            const head_load load = rest_on_head(fixture, 0.2f);
            REQUIRE(load.half < controller_of(fixture, load.character).radius);
            for (u32 step = 1; step <= 360; ++step) {
                const f32 speed = std::min(0.5f, 0.25f * STEP * static_cast<f32>(step));
                drive(fixture, load.character, math::vec3(speed, 0.0f, 0.0f), 1);
            }
            CHECK(still_on_head(fixture, load));
        });
    }

    TEST_CASE("regression - #359 a character that may not walk under objects is held by the crate on its head") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        const head_load load = rest_on_head(fixture, 0.5f);
        physics::character_controller settings = controller_of(fixture, load.character);
        settings.flags = physics::character_flags::STICK_TO_FLOOR | physics::character_flags::WALK_STAIRS |
          physics::character_flags::APPLY_GRAVITY;
        CONJURE_REQUIRE_OK(fixture.world.set<physics::character_controller>(load.character, settings));
        const f32 start = fixture.position_of(load.character).x;
        drive(fixture, load.character, math::vec3(4.0f, 0.0f, 0.0f), 60);
        CHECK(std::abs(fixture.position_of(load.character).x - start) < 0.1f);
        CHECK(still_on_head(fixture, load));
    }

    TEST_CASE("regression - #359 a crate stays still and awake on a standing character") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        const head_load load = rest_on_head(fixture, 0.5f);
        const math::vec3 start = fixture.position_of(load.crate);
        for (u32 step = 0; step < 300; ++step) {
            CAPTURE(step);
            fixture.run_step();
            CHECK(glm::length(fixture.position_of(load.crate) - start) <= 0.01f);
        }
        CHECK(still_on_head(fixture, load));
        CHECK_FALSE(fixture.physics.is_sleeping(load.crate));
        CHECK_FALSE(fixture.physics.is_sleeping(load.character));
    }

    TEST_CASE("regression - #359 a crate landing on a walking character feels friction on the first contact") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        physics::character_controller controller = {};
        controller.flags = physics::character_flags::NONE;
        controller.padding = 0.0f;
        controller.velocity.x = 1.0f;
        const ecs::entity character = fixture.spawn_character(math::vec3(0.0f), controller);
        // Before gravity the crate is 1 mm clear, directly above the head's destination. Only the
        // solid contact during the body step can accelerate the crate along x.
        const ecs::entity crate = fixture.spawn_box(math::vec3(STEP, controller.height + 0.501f, 0.0f));
        fixture.run_step();
        const auto events = fixture.physics.contact_events();
        REQUIRE(events.size() == 1);
        CHECK(involves(events.front(), character, crate));
        CHECK(events.front().kind == physics::contact_kind::ENTER);
        const auto &body = CONJURE_REQUIRE_NOT_NULL(fixture.world.get<physics::rigid_body>(crate));
        CHECK(body.linearVelocity.x > 0.001f);
    }

    TEST_CASE("regression - #359 friction pulls the crate in the walking direction in either body order") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        bool boxFirst = false;
        bool slippery = false;
        SUBCASE("capsule first") {}
        SUBCASE("box first") {
            boxFirst = true;
        }
        SUBCASE("frictionless crate") {
            slippery = true;
        }
        const head_load load = rest_on_head(fixture, 0.5f, 1.0f, boxFirst);
        if (slippery) {
            physics::physics_material material = {};
            material.friction = 0.0f;
            CONJURE_REQUIRE_OK(fixture.world.add<physics::physics_material>(load.crate, material));
        }
        CONJURE_REQUIRE_OK(fixture.physics.character_move(load.character, math::vec3(1.0f, 0.0f, 0.0f)));
        fixture.run_step();
        const auto &body = CONJURE_REQUIRE_NOT_NULL(fixture.world.get<physics::rigid_body>(load.crate));
        if (slippery) {
            CHECK(std::abs(body.linearVelocity.x) < 0.001f);
        } else {
            CHECK(body.linearVelocity.x > 0.001f);
            CHECK(body.linearVelocity.x < 1.0f);
        }
    }

    TEST_CASE("regression - #359 a blocked stair cannot lift the character into its crate or drive it forward") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        const head_load load = rest_on_head(fixture, 0.5f);
        // A 30 cm stair, normally climbable, right at the front of the padded capsule.
        (void)fixture.spawn_box(
          math::vec3(1.32f, 0.15f, 0.0f),
          physics::motion_type::STATIC,
          math::vec3(1.0f, 0.15f, 2.0f)
        );
        const math::vec3 start = fixture.position_of(load.crate);
        drive(fixture, load.character, math::vec3(2.0f, 0.0f, 0.0f), 10);
        CHECK(fixture.position_of(load.character).y < 0.02f);
        CHECK(glm::length(fixture.position_of(load.crate) - start) < 0.01f);
    }

    TEST_CASE("regression - #359 only a crate heavier than the character holds it back") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        f32 mass = physics::character_controller{}.mass;
        SUBCASE("equal mass") {}
        SUBCASE("heavier by one kilogram") {
            mass += 1.0f;
        }
        const head_load load = rest_on_head(fixture, 0.5f, mass);
        const f32 start = fixture.position_of(load.character).x;
        drive(fixture, load.character, math::vec3(4.0f, 0.0f, 0.0f), 60);
        const f32 travel = fixture.position_of(load.character).x - start;
        if (mass > controller_of(fixture, load.character).mass) {
            CHECK(std::abs(travel) < 0.01f);
        } else {
            CHECK(std::abs(travel - 4.0f) <= 0.08f);
        }
    }

    TEST_CASE("regression - #359 a jump keeps the crate between the character and the ceiling") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        const head_load load = rest_on_head(fixture, 0.5f);
        const f32 ceiling = fixture.position_of(load.crate).y + load.half + 0.04f;
        (void)fixture.spawn_box(
          math::vec3(0.0f, ceiling + 0.1f, 0.0f),
          physics::motion_type::STATIC,
          math::vec3(3.0f, 0.1f, 3.0f)
        );
        CONJURE_REQUIRE_OK(fixture.physics.character_move(load.character, math::vec3(0.0f, 6.0f, 0.0f)));
        for (u32 step = 0; step < 60; ++step) {
            CAPTURE(step);
            fixture.run_step();
            const auto pose = fixture.physics.body_pose(load.crate);
            REQUIRE(pose.has_value());
            const math::vec3 axis = glm::conjugate(pose->rotation) * math::vec3(0.0f, 1.0f, 0.0f);
            const f32 reach = load.half * (std::abs(axis.x) + std::abs(axis.y) + std::abs(axis.z));
            CHECK(pose->position.y + reach <= ceiling + 0.02f);
            const auto &controller = controller_of(fixture, load.character);
            const f32 head = fixture.position_of(load.character).y + controller.height + controller.padding;
            CHECK(head <= pose->position.y - reach + 0.02f);
        }
    }

    TEST_CASE("regression - #359 losing a character support wakes a calm crate before it falls asleep in air") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        drawn_poses view(fixture);
        const head_load load = rest_on_head(fixture, 0.5f);
        const math::vec3 away(5.0f, 0.0f, 0.0f);
        SUBCASE("destroyed") {
            CONJURE_REQUIRE_OK(fixture.world.destroy_entity(load.character));
        }
        SUBCASE("teleported") {
            math::transform pose = {};
            pose.position = away;
            CONJURE_REQUIRE_OK(fixture.physics.teleport(load.character, pose));
        }
        SUBCASE("moved through the transform") {
            view.move_to(load.character, away);
        }
        SUBCASE("switched off") {
            CONJURE_REQUIRE_OK(view.scene.set_enabled(load.character, false));
        }
        check_support_lost(fixture, load);
    }

    TEST_CASE("regression - #359 a nearby crate sleeps through yaw and wakes on a tilt") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        (void)fixture.spawn_ground();
        const ecs::entity character = fixture.spawn_character(math::vec3(0.0f));
        // The nearest corner is inside the capsule's bounds on both axes but 0.40 m from its axis.
        // Only the support query can wake the crate here. A solid contact would keep it awake throughout.
        const ecs::entity crate =
          fixture.spawn_box(math::vec3(0.48f, 0.2f, 0.48f), physics::motion_type::DYNAMIC, math::vec3(0.2f));
        fixture.run_steps(120);
        REQUIRE(fixture.settled(crate));

        const math::vec3 up(0.0f, 1.0f, 0.0f);
        for (u32 step = 1; step <= 60; ++step) {
            const math::quat yaw = glm::angleAxis(math::radians(1.7f * static_cast<f32>(step)), up);
            CONJURE_REQUIRE_NOT_NULL(fixture.world.get<scene::local_transform>(character)).rotation = yaw;
            fixture.run_step();
            CAPTURE(step);
            const auto pose = fixture.physics.body_pose(character);
            REQUIRE(pose.has_value());
            CHECK(math::same_rotation(pose->rotation, yaw, 1.0e-4f));
            REQUIRE(fixture.settled(crate));
        }

        auto &local = CONJURE_REQUIRE_NOT_NULL(fixture.world.get<scene::local_transform>(character));
        local.rotation = glm::angleAxis(math::radians(1.7f), math::vec3(1.0f, 0.0f, 0.0f)) * local.rotation;
        fixture.physics.push_transforms(STEP);
        CHECK_FALSE(fixture.physics.is_sleeping(crate));
    }

    TEST_CASE("regression - #359 tipping the character wakes the crate before it reaches the lower capsule") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        const head_load load = rest_on_head(fixture, 0.5f);
        const f32 before = fixture.position_of(load.crate).y;
        auto &local = CONJURE_REQUIRE_NOT_NULL(fixture.world.get<scene::local_transform>(load.character));
        local.rotation = glm::angleAxis(math::radians(60.0f), math::vec3(0.0f, 0.0f, 1.0f));
        fixture.run_steps(7);
        CHECK_FALSE(fixture.physics.is_sleeping(load.crate));
        CHECK(fixture.position_of(load.crate).y < before - 0.05f);
    }

    TEST_CASE("regression - #359 rebuilding a shorter character wakes a crate on its old head") {
        // Lean the capsule over so the crate misses the new head and lands on the floor. Only height changes.
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        (void)fixture.spawn_ground();
        const physics::character_controller controller = {};
        const f32 angle = math::radians(45.0f);
        const f32 feet = controller.radius * (1.0f - std::cos(angle));
        const f32 topCentre = controller.height - controller.radius;
        head_load load = {};
        load.character = fixture.spawn_character(math::vec3(0.0f, feet, 0.0f));
        auto &local = CONJURE_REQUIRE_NOT_NULL(fixture.world.get<scene::local_transform>(load.character));
        local.rotation = glm::angleAxis(-angle, math::vec3(0.0f, 0.0f, 1.0f));
        load.half = 0.2f;
        const f32 top = feet + topCentre * std::cos(angle) + controller.radius + controller.padding;
        load.crate = fixture.spawn_box(
          math::vec3(topCentre * std::sin(angle), top + load.half + 0.05f, 0.0f),
          physics::motion_type::DYNAMIC,
          math::vec3(load.half)
        );
        fixture.run_steps(120);
        CHECK(std::abs(fixture.position_of(load.crate).y - top - load.half) < 0.03f);
        CHECK_FALSE(fixture.physics.is_sleeping(load.crate));
        auto &edited = CONJURE_REQUIRE_NOT_NULL(fixture.world.get<physics::character_controller>(load.character));
        edited.height = 0.8f;
        check_support_lost(fixture, load);
    }

    TEST_CASE("character_controller - a raycast hits the character's inner body") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        (void)fixture.spawn_ground();
        const ecs::entity character = fixture.spawn_character(math::vec3(0.0f, 0.0f, 0.0f));
        fixture.run_steps(5);
        math::ray ray = {};
        ray.origin = math::vec3(0.0f, 1.0f, 5.0f);
        ray.direction = math::vec3(0.0f, 0.0f, -1.0f);
        const std::optional<physics::raycast_hit> hit = fixture.physics.raycast(ray, 20.0f);
        REQUIRE(hit.has_value());
        CHECK(hit->entity == character);
        CHECK(std::abs(hit->distance - (5.0f - 0.3f)) < 0.03f);
        const std::optional<math::transform> pose = fixture.physics.body_pose(character);
        REQUIRE(pose.has_value());
        CHECK(pose->position.y == doctest::Approx(0.0f).epsilon(0.05));
        CHECK(fixture.world.has<scene::interpolated_transform>(character));
    }

    TEST_CASE("character_capsule_of - the capsule the world collides with: its radius, cylinder and lift") {
        // The defaults: radius 0.3, height 1.8, so a cylinder 1.2 tall whose capsule's feet sit at the origin.
        const physics::character_capsule standard = physics::character_capsule_of({});
        CHECK(standard.radius == doctest::Approx(0.3f));
        CHECK(standard.halfHeight == doctest::Approx(0.6f));
        CHECK(standard.lift == doctest::Approx(0.9f));
        // Negative dimensions count by their size; a height below the diameter keeps a centimetre of cylinder, and
        // a radius of nothing a centimetre.
        physics::character_controller odd = {};
        odd.radius = -0.5f;
        odd.height = -3.0f;
        CHECK(physics::character_capsule_of(odd) == physics::character_capsule{0.5f, 1.0f, 1.5f});
        odd.radius = 1.0f;
        odd.height = 1.0f;
        CHECK(physics::character_capsule_of(odd).halfHeight == doctest::Approx(0.01f));
        CHECK(physics::character_capsule_of(odd).lift == doctest::Approx(1.01f));
        odd.radius = 0.0f;
        CHECK(physics::character_capsule_of(odd).radius == doctest::Approx(0.01f));

        // The world's character is that capsule: a ray along -y from above meets its top at 2 * lift, one along -z
        // at its middle height meets its side at the radius.
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = test_settings();
        settings.gravity = math::vec3(0.0f);
        physics_fixture fixture(jobs, settings);
        physics::character_controller tall = {};
        tall.radius = 0.5f;
        tall.height = 3.0f;
        tall.flags = physics::character_flags::NONE;
        const ecs::entity character = fixture.spawn_character(math::vec3(0.0f, 0.0f, 0.0f), tall);
        fixture.run_steps(2);
        const physics::character_capsule capsule = physics::character_capsule_of(tall);
        math::ray down = {};
        down.origin = math::vec3(0.0f, 10.0f, 0.0f);
        down.direction = math::vec3(0.0f, -1.0f, 0.0f);
        const std::optional<physics::raycast_hit> top = fixture.physics.raycast(down, 20.0f);
        REQUIRE(top.has_value());
        CHECK(top->entity == character);
        CHECK(std::abs((10.0f - top->distance) - 2.0f * capsule.lift) < 0.03f);
        math::ray across = {};
        across.origin = math::vec3(0.0f, capsule.lift, 5.0f);
        across.direction = math::vec3(0.0f, 0.0f, -1.0f);
        const std::optional<physics::raycast_hit> side = fixture.physics.raycast(across, 20.0f);
        REQUIRE(side.has_value());
        CHECK(std::abs((5.0f - side->distance) - capsule.radius) < 0.03f);
    }

    TEST_CASE("character_controller - character_move on a non-character is NOT_A_CHARACTER and drives a character") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        (void)fixture.spawn_ground();
        const ecs::entity box = fixture.spawn_box(math::vec3(5.0f, 0.5f, 0.0f));
        const ecs::entity character = fixture.spawn_character(math::vec3(0.0f, 0.0f, 0.0f));
        fixture.run_step();
        CONJURE_CHECK_ERROR(
          fixture.physics.character_move(box, math::vec3(1.0f, 0.0f, 0.0f)),
          physics::physics_error::NOT_A_CHARACTER
        );
        CHECK_FALSE(fixture.physics.character_ground(box).has_value());
        for (u32 step = 0; step < 60; ++step) {
            CAPTURE(step);
            CONJURE_REQUIRE_OK(fixture.physics.character_move(character, math::vec3(0.0f, 0.0f, -1.0f)));
            fixture.run_step();
        }
        CHECK(fixture.position_of(character).z == doctest::Approx(-1.0f).epsilon(0.1));
    }

    TEST_CASE("character_controller - rigid_body and character_controller together warn and the character wins") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        (void)fixture.spawn_ground();
        const ecs::entity both = fixture.create_at(math::vec3(0.0f, 0.0f, 0.0f));
        CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(both));
        CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(both));
        CONJURE_REQUIRE_OK(fixture.world.add<physics::character_controller>(both));
        testing::log_capture logs = {};
        fixture.run_steps(5);
        CHECK(logs.contains(core::log_level::WARN, "CONFLICTING_BODY_COMPONENTS"));
        CHECK(fixture.physics.character_ground(both).has_value());
        CHECK(fixture.physics.stats().characters == 1);
        CHECK(fixture.physics.body_count() == 2);
        // Removing the character component destroys the character; the colliders then rebuild a body.
        CONJURE_REQUIRE_OK(fixture.world.remove<physics::character_controller>(both));
        CHECK_FALSE(fixture.physics.has_body(both));
        fixture.run_steps(2);
        CHECK(fixture.physics.has_body(both));
        CHECK_FALSE(fixture.physics.character_ground(both).has_value());
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("character_controller - changing the radius rebuilds the character in place") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        (void)fixture.spawn_ground();
        const ecs::entity character = fixture.spawn_character(math::vec3(0.0f, 0.0f, 0.0f));
        fixture.run_steps(5);
        math::ray ray = {};
        ray.origin = math::vec3(5.0f, 0.9f, 0.0f);
        ray.direction = math::vec3(-1.0f, 0.0f, 0.0f);
        std::optional<physics::raycast_hit> hit = fixture.physics.raycast(ray, 20.0f);
        REQUIRE(hit.has_value());
        CHECK(std::abs(hit->distance - 4.7f) < 0.03f);
        physics::character_controller *controller = fixture.world.get<physics::character_controller>(character);
        REQUIRE(controller != nullptr);
        controller->radius = 0.6f;
        fixture.run_steps(5);
        hit = fixture.physics.raycast(ray, 20.0f);
        REQUIRE(hit.has_value());
        CHECK(hit->entity == character);
        CHECK(std::abs(hit->distance - 4.4f) < 0.03f);
        CHECK(fixture.physics.stats().characters == 1);
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("regression - review 5 a character_controller added to an existing body wins over it") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        (void)fixture.spawn_ground();
        const ecs::entity late = fixture.create_at(math::vec3(0.0f, 0.0f, 0.0f));
        CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(late));
        CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(late));
        fixture.run_steps(2);
        REQUIRE(fixture.physics.has_body(late));
        CHECK(fixture.physics.stats().characters == 0);

        testing::log_capture logs = {};
        CONJURE_REQUIRE_OK(fixture.world.add<physics::character_controller>(late));
        // The body went at once; the character arrives with the next push.
        CHECK_FALSE(fixture.physics.has_body(late));
        fixture.run_steps(3);
        CHECK(logs.contains(core::log_level::WARN, "CONFLICTING_BODY_COMPONENTS"));
        CHECK(fixture.physics.has_body(late));
        CHECK(fixture.physics.stats().characters == 1);
        CHECK(fixture.physics.character_ground(late).has_value());
        CHECK(fixture.world.has<scene::interpolated_transform>(late));
        CHECK(fixture.physics.body_count() == 2);
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("character_controller - teleport moves a character and move_kinematic is refused") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        (void)fixture.spawn_ground();
        const ecs::entity character = fixture.spawn_character(math::vec3(0.0f, 0.0f, 0.0f));
        fixture.run_steps(5);
        math::transform pose = {};
        pose.position = math::vec3(5.0f, 0.0f, -3.0f);
        pose.rotation = glm::angleAxis(0.5f, math::vec3(0.0f, 1.0f, 0.0f));
        CONJURE_REQUIRE_OK(fixture.physics.teleport(character, pose));
        fixture.physics.push_transforms(STEP);
        std::optional<math::transform> joltPose = fixture.physics.body_pose(character);
        REQUIRE(joltPose.has_value());
        CHECK(testing::approx_equal(joltPose->position, pose.position, 1.0e-4f));
        CHECK(testing::approx_equal(joltPose->rotation, pose.rotation, 1.0e-4f));
        fixture.physics.step(STEP);
        fixture.physics.pull_transforms();
        fixture.physics.collect_contact_events();
        const scene::interpolated_transform *interpolated = fixture.world.get<scene::interpolated_transform>(character);
        REQUIRE(interpolated != nullptr);
        CHECK(testing::approx_equal(interpolated->previous.position, pose.position, 0.05f));
        CHECK(fixture.transform_position(character).x == doctest::Approx(5.0f).epsilon(0.01));
        CHECK(fixture.transform_position(character).z == doctest::Approx(-3.0f).epsilon(0.01));
        fixture.run_steps(5);
        CHECK(fixture.physics.character_ground(character) == physics::ground_state::ON_GROUND);

        // A character is not a kinematic body: move_kinematic is refused at the call, nothing is queued.
        CONJURE_CHECK_ERROR(fixture.physics.move_kinematic(character, pose), physics::physics_error::WRONG_BODY_KIND);
        fixture.run_step();
        CHECK(fixture.physics.stats().droppedCommands == 0);
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("regression - code sweep F413 wake and sleep on a character succeed and change nothing") {
        // Both used to be queued, then dropped and counted by the push. A character never sleeps, so they are
        // no-ops like on a static body.
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        (void)fixture.spawn_ground();
        const ecs::entity character = fixture.spawn_character(math::vec3(0.0f, 0.0f, 0.0f));
        // Still pending: accepted, and a no-op once the push has made the character.
        CONJURE_CHECK_OK(fixture.physics.wake(character));
        CONJURE_CHECK_OK(fixture.physics.sleep(character));
        fixture.run_steps(5);
        REQUIRE(fixture.physics.has_body(character));
        CHECK(fixture.physics.stats().droppedCommands == 0);

        CONJURE_CHECK_OK(fixture.physics.sleep(character));
        CONJURE_CHECK_OK(fixture.physics.wake(character));
        for (u32 step = 0; step < 30; ++step) {
            CAPTURE(step);
            CONJURE_REQUIRE_OK(fixture.physics.sleep(character));
            CONJURE_REQUIRE_OK(fixture.physics.character_move(character, math::vec3(1.0f, 0.0f, 0.0f)));
            fixture.run_step();
        }
        // sleep did not stop the character: it walked half a metre in half a second.
        CHECK(fixture.position_of(character).x == doctest::Approx(0.5f).epsilon(0.1));
        CHECK(fixture.physics.character_ground(character) == physics::ground_state::ON_GROUND);
        CHECK(fixture.physics.stats().droppedCommands == 0);
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("character_controller - a body command on a character is WRONG_BODY_KIND and leaves it alone") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        (void)fixture.spawn_ground();
        const ecs::entity character = fixture.spawn_character(math::vec3(0.0f, 0.0f, 0.0f));
        fixture.run_steps(5);
        const math::vec3 before = fixture.position_of(character);
        const math::vec3 push = math::vec3(50.0f, 0.0f, 0.0f);
        CONJURE_CHECK_ERROR(fixture.physics.add_force(character, push), physics::physics_error::WRONG_BODY_KIND);
        CONJURE_CHECK_ERROR(fixture.physics.add_impulse(character, push), physics::physics_error::WRONG_BODY_KIND);
        CONJURE_CHECK_ERROR(
          fixture.physics.set_linear_velocity(character, push),
          physics::physics_error::WRONG_BODY_KIND
        );
        fixture.run_steps(5);
        CHECK(testing::approx_equal(fixture.position_of(character), before, 1.0e-2f));
        CHECK(fixture.physics.stats().droppedCommands == 0);

        // The same commands sent while the character is still pending are accepted, then dropped and counted.
        const ecs::entity late = fixture.spawn_character(math::vec3(5.0f, 0.0f, 0.0f));
        CONJURE_CHECK_OK(fixture.physics.add_force(late, push));
        CONJURE_CHECK_OK(fixture.physics.set_linear_velocity(late, push));
        fixture.run_steps(5);
        CHECK(fixture.physics.stats().droppedCommands == 2);
        CHECK(fixture.position_of(late).x == doctest::Approx(5.0f).epsilon(0.01));

        // With a rigid_body next to the controller the character still wins, at the call as in the world.
        testing::log_capture logs = {};
        CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(character));
        CHECK(logs.contains(core::log_level::WARN, "CONFLICTING_BODY_COMPONENTS"));
        CONJURE_CHECK_ERROR(fixture.physics.add_force(character, push), physics::physics_error::WRONG_BODY_KIND);
        CONJURE_CHECK_OK(fixture.physics.character_move(character, math::vec3(0.0f)));
    }

    TEST_CASE("character_controller - under a rotated parent the local_transform composes to the body pose") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        (void)fixture.spawn_ground();
        const ecs::entity parent = fixture.create_at(math::vec3(10.0f, 0.0f, 0.0f));
        scene::local_transform *parentLocal = fixture.world.get<scene::local_transform>(parent);
        REQUIRE(parentLocal != nullptr);
        parentLocal->rotation = glm::angleAxis(1.0f, math::vec3(0.0f, 1.0f, 0.0f));
        const ecs::entity character = fixture.spawn_character(math::vec3(0.0f, 0.0f, 0.0f));
        scene::parent link = {};
        link.value = parent;
        CONJURE_REQUIRE_OK(fixture.world.add<scene::parent>(character, link));
        drive(fixture, character, math::vec3(1.0f, 0.0f, 0.0f), 60);

        const std::optional<math::transform> pose = fixture.physics.body_pose(character);
        REQUIRE(pose.has_value());
        const scene::local_transform *childLocal = fixture.world.get<scene::local_transform>(character);
        REQUIRE(childLocal != nullptr);
        const math::transform composed = parentLocal->to_transform() * childLocal->to_transform();
        CHECK(testing::approx_equal(composed.position, pose->position, 1.0e-3f));
        CHECK(testing::approx_equal(composed.rotation, pose->rotation, 1.0e-3f));
        // Walked 1 m along world x from the parent's origin, on the ground.
        CHECK(pose->position.x == doctest::Approx(11.0f).epsilon(0.05));
        CHECK(pose->position.y == doctest::Approx(0.0f).epsilon(0.05));
        CHECK(fixture.physics.character_ground(character) == physics::ground_state::ON_GROUND);
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("character_controller - the character limit keeps extra characters pending with an ERROR") {
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = test_settings();
        settings.maxCharacters = 1;
        physics_fixture fixture(jobs, settings);
        (void)fixture.spawn_character(math::vec3(0.0f, 0.0f, 0.0f));
        const ecs::entity second = fixture.spawn_character(math::vec3(3.0f, 0.0f, 0.0f));
        testing::log_capture logs = {};
        logs.allow_errors();
        fixture.run_steps(3);
        CHECK(fixture.physics.stats().characters == 1);
        CHECK_FALSE(fixture.physics.has_body(second));
        CHECK(logs.contains(core::log_level::ERR, "BODY_LIMIT_REACHED"));
    }

    TEST_CASE("regression - #349 a character that waits for the character limit is drawn where it is moved to") {
        // The character_controller brought interpolated_transform at once, and a character the limit keeps
        // waiting has no body to write it: it was drawn where it stood when the component arrived.
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = test_settings();
        settings.maxCharacters = 1;
        physics_fixture fixture(jobs, settings);
        drawn_poses drawn(fixture);
        const ecs::entity first = fixture.spawn_character(math::vec3(0.0f, 0.0f, 0.0f));
        const ecs::entity second = drawn.create_at(math::vec3(3.0f, 0.0f, 0.0f));
        CONJURE_REQUIRE_OK(fixture.world.add<physics::character_controller>(second));
        testing::log_capture logs = {};
        logs.allow_errors();
        fixture.run_steps(2);
        REQUIRE_FALSE(fixture.physics.has_body(second));
        CHECK_FALSE(fixture.world.has<scene::interpolated_transform>(second));
        drawn.move_to(second, math::vec3(6.0f, 0.0f, 0.0f));
        CHECK(drawn.draw(second).x == doctest::Approx(6.0f));

        // Room is made: the character starts where the entity is, and is drawn there.
        CONJURE_REQUIRE_OK(fixture.world.remove<physics::character_controller>(first));
        fixture.run_step();
        REQUIRE(fixture.physics.has_body(second));
        CHECK(fixture.world.has<scene::interpolated_transform>(second));
        CHECK(drawn.draw(second).x == doctest::Approx(6.0f));
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("regression - code sweep F421 a runtime scale change reaches the character's interpolated pose") {
        // The render pose kept the scale the character had when it was created.
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        (void)fixture.spawn_ground();
        const ecs::entity parent = fixture.create_at(math::vec3(0.0f));
        const ecs::entity character = fixture.spawn_character(math::vec3(0.0f));
        ecs::entity scaled = character;
        SUBCASE("its own scale") {}
        SUBCASE("the scale of its parent") {
            scene::parent link = {};
            link.value = parent;
            CONJURE_REQUIRE_OK(fixture.world.add<scene::parent>(character, link));
            scaled = parent;
        }
        fixture.run_steps(5);
        const scene::interpolated_transform *interpolated = fixture.world.get<scene::interpolated_transform>(character);
        REQUIRE(interpolated != nullptr);
        REQUIRE(interpolated->current.scale == math::vec3(1.0f));
        const math::vec3 before = fixture.position_of(character);

        const math::vec3 scale = math::vec3(2.0f, 3.0f, 2.0f);
        scene::local_transform *local = fixture.world.get<scene::local_transform>(scaled);
        REQUIRE(local != nullptr);
        local->scale = scale;
        fixture.run_steps(2);
        interpolated = fixture.world.get<scene::interpolated_transform>(character);
        REQUIRE(interpolated != nullptr);
        CHECK(interpolated->current.scale == scale);
        CHECK(interpolated->previous.scale == scale);

        // And back again, which a scale remembered from creation would also have hidden.
        local = fixture.world.get<scene::local_transform>(scaled);
        REQUIRE(local != nullptr);
        local->scale = math::vec3(1.0f);
        fixture.run_steps(2);
        interpolated = fixture.world.get<scene::interpolated_transform>(character);
        REQUIRE(interpolated != nullptr);
        CHECK(interpolated->current.scale == math::vec3(1.0f));

        // The capsule is not scaled: the same character stands where it stood (a parent's scale moves it by
        // the few millimetres its feet are away from the parent's origin, and it settles again).
        fixture.run_steps(10);
        CHECK(testing::approx_equal(fixture.position_of(character), before, 0.05f));
        CHECK(fixture.physics.character_ground(character) == physics::ground_state::ON_GROUND);
        CHECK(fixture.physics.stats().characters == 1);
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("regression - code sweep F421 a character standing on a moving platform is carried with it") {
        // The step followed the ground's vertical velocity only, so a platform slid away under a character.
        for_each_platform_drive([](platform_drive drive) {
            core::jobs::job_system jobs = {};
            physics_fixture fixture(jobs);
            const moving_platform moving = spawn_platform(fixture, drive);
            const ecs::entity character = fixture.spawn_character(math::vec3(0.0f));
            fixture.run_steps(10);
            REQUIRE(fixture.physics.character_ground(character) == physics::ground_state::ON_GROUND);
            const math::vec3 before = offset_on(fixture, character, moving);

            ride(fixture, moving, 60);
            CHECK(fixture.position_of(moving.entity).x == doctest::Approx(2.0f).epsilon(0.01));
            CHECK(testing::approx_equal(offset_on(fixture, character, moving), before, 0.01f));
            const physics::character_controller &controller = controller_of(fixture, character);
            CHECK(controller.ground == physics::ground_state::ON_GROUND);
            CHECK(controller.groundEntity == moving.entity);
            // It moves at 2 m/s and its velocity still reads zero: the component holds the character's own.
            CHECK(testing::approx_equal(controller.velocity, math::vec3(0.0f), 1.0e-4f));
            CHECK(fixture.transform_position(character) == fixture.position_of(character));

            // The platform stops, and so does the character: nothing of the carrying is left in it.
            const math::vec3 stopped = fixture.position_of(character);
            for (u32 step = 0; step < 10; ++step) {
                CAPTURE(step);
                step_platform(fixture, moving, math::vec3(0.0f));
            }
            CHECK(testing::approx_equal(fixture.position_of(character), stopped, 1.0e-3f));
            CONJURE_CHECK_OK(fixture.physics.validate());
        });
    }

    TEST_CASE("character_controller - a velocity on a moving platform is relative to it and does not compound") {
        for_each_platform_drive([](platform_drive drive) {
            core::jobs::job_system jobs = {};
            physics_fixture fixture(jobs);
            const moving_platform moving = spawn_platform(fixture, drive);
            const ecs::entity character = fixture.spawn_character(math::vec3(0.0f));
            fixture.run_steps(10);
            ride(fixture, moving, 10);
            const math::vec3 before = offset_on(fixture, character, moving);
            const math::vec3 walk = math::vec3(0.0f, 0.0f, 1.0f);

            bool everyStep = false;
            SUBCASE("written into the component once") {
                physics::character_controller *controller = fixture.world.get<physics::character_controller>(character);
                REQUIRE(controller != nullptr);
                controller->velocity = walk;
            }
            SUBCASE("sent with character_move every step") {
                everyStep = true;
            }
            for (u32 step = 0; step < 60; ++step) {
                CAPTURE(step);
                if (everyStep) {
                    CONJURE_REQUIRE_OK(fixture.physics.character_move(character, walk));
                }
                step_platform(fixture, moving, PLATFORM_VELOCITY);
                // Read back every step: a pull that left the ground's share in would feed it to the next step.
                CHECK(testing::approx_equal(controller_of(fixture, character).velocity, walk, 1.0e-4f));
            }
            // One metre across the platform in a second, and no drift along the way the platform moves.
            const math::vec3 walked = offset_on(fixture, character, moving) - before;
            CHECK(walked.z == doctest::Approx(1.0f).epsilon(0.02));
            CHECK(std::abs(walked.x) < 0.01f);
            CHECK(controller_of(fixture, character).ground == physics::ground_state::ON_GROUND);
        });
    }

    TEST_CASE("character_controller - a jump off a moving platform keeps the platform's speed until it lands") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        const moving_platform moving = spawn_platform(fixture, platform_drive::TRANSFORM);
        const ecs::entity character = fixture.spawn_character(math::vec3(0.0f));
        fixture.run_steps(10);
        ride(fixture, moving, 10);
        const math::vec3 before = offset_on(fixture, character, moving);

        bool platformStops = false;
        SUBCASE("the platform keeps moving and the character lands where it jumped") {}
        SUBCASE("the platform stops under the jump and the character lands ahead of where it jumped") {
            platformStops = true;
        }
        physics::character_controller *jumping = fixture.world.get<physics::character_controller>(character);
        REQUIRE(jumping != nullptr);
        jumping->velocity.y = 5.0f;
        u32 airborne = 0;
        for (u32 step = 0; step < 90; ++step) {
            // The platform still moves during the step of the jump itself: that is the speed the character takes.
            const bool moves = !platformStops || step == 0;
            const f32 xBefore = fixture.position_of(character).x;
            step_platform(fixture, moving, moves ? PLATFORM_VELOCITY : math::vec3(0.0f));
            const physics::character_controller &controller = controller_of(fixture, character);
            if (controller.ground != physics::ground_state::IN_AIR) {
                continue;
            }
            ++airborne;
            CAPTURE(step);
            // In the air it goes on at the platform's 2 m/s, and its velocity still reads its own: none along x.
            const f32 moved = fixture.position_of(character).x - xBefore;
            CHECK(moved == doctest::Approx(PLATFORM_VELOCITY.x * STEP).epsilon(0.01));
            CHECK(std::abs(controller.velocity.x) < 1.0e-4f);
        }
        // 5 m/s upwards under 9.81 m/s2 is about a second in the air.
        CHECK(airborne > 50);
        CHECK(airborne < 70);
        const physics::character_controller &landed = controller_of(fixture, character);
        CHECK(landed.ground == physics::ground_state::ON_GROUND);
        CHECK(landed.groundEntity == moving.entity);
        CHECK(testing::approx_equal(landed.velocity, math::vec3(0.0f), 1.0e-4f));
        const f32 ahead = offset_on(fixture, character, moving).x - before.x;
        if (platformStops) {
            // It flew on for as long as it was in the air (give or take the step it left and the one it landed in).
            CHECK(ahead == doctest::Approx(PLATFORM_VELOCITY.x * static_cast<f32>(airborne) * STEP).epsilon(0.05));
        } else {
            CHECK(std::abs(ahead) < 0.02f);
        }
        // Landed, it takes the velocity of the ground it stands on again: it stays put on the platform.
        const math::vec3 settledOffset = offset_on(fixture, character, moving);
        for (u32 step = 0; step < 10; ++step) {
            CAPTURE(step);
            step_platform(fixture, moving, platformStops ? math::vec3(0.0f) : PLATFORM_VELOCITY);
        }
        CHECK(testing::approx_equal(offset_on(fixture, character, moving), settledOffset, 1.0e-3f));
    }

    TEST_CASE("character_controller - a teleport ends what the moving ground carried the character with") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        const moving_platform moving = spawn_platform(fixture, platform_drive::TRANSFORM);
        const ecs::entity landing = fixture.spawn_box(
          math::vec3(100.0f, -0.5f, 0.0f),
          physics::motion_type::STATIC,
          math::vec3(5.0f, 0.5f, 5.0f)
        );
        const ecs::entity character = fixture.spawn_character(math::vec3(0.0f));
        fixture.run_steps(10);
        ride(fixture, moving, 20);
        REQUIRE(controller_of(fixture, character).groundEntity == moving.entity);

        // Three metres above the landing place: the character is in the air from the first step on.
        const math::vec3 target = math::vec3(100.0f, 3.0f, 0.0f);
        SUBCASE("through the teleport command") {
            math::transform pose = {};
            pose.position = target;
            CONJURE_REQUIRE_OK(fixture.physics.teleport(character, pose));
        }
        SUBCASE("through its local_transform") {
            scene::local_transform *local = fixture.world.get<scene::local_transform>(character);
            REQUIRE(local != nullptr);
            local->position = target;
        }
        // A pull between the push that teleports and the next step already reads the character's own velocity,
        // not the 2 m/s the last step gave Jolt.
        fixture.physics.push_transforms(STEP);
        fixture.physics.pull_transforms();
        CHECK(std::abs(controller_of(fixture, character).velocity.x) < 1.0e-4f);
        CHECK(testing::approx_equal(fixture.position_of(character), target, 1.0e-4f));
        for (u32 step = 0; step < 90; ++step) {
            step_platform(fixture, moving, PLATFORM_VELOCITY);
            CAPTURE(step);
            // Straight down: neither the step after the teleport nor the fall takes the platform's 2 m/s along.
            CHECK(std::abs(fixture.position_of(character).x - target.x) < 1.0e-3f);
            CHECK(std::abs(controller_of(fixture, character).velocity.x) < 1.0e-4f);
        }
        const physics::character_controller &controller = controller_of(fixture, character);
        CHECK(controller.ground == physics::ground_state::ON_GROUND);
        CHECK(controller.groundEntity == landing);
        CHECK(fixture.position_of(character).y == doctest::Approx(0.0f).epsilon(0.05));
    }

    TEST_CASE("character_controller - a character parented to the platform under its feet moves with it once") {
        // The parent's motion reaches the character as a teleport in every push; the ground's velocity on top of
        // that would move it twice as far as the platform. That holds for the horizontal part, which the step
        // after a teleport leaves out, and not for a parent that rises (the last SUBCASE).
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        const moving_platform moving = spawn_platform(fixture, platform_drive::TRANSFORM);
        // The platform's origin is its centre, a quarter of a metre below its top face.
        const ecs::entity character = fixture.spawn_character(math::vec3(0.0f, 0.25f, 0.0f));
        scene::parent link = {};
        link.value = moving.entity;
        CONJURE_REQUIRE_OK(fixture.world.add<scene::parent>(character, link));
        fixture.run_steps(10);
        REQUIRE(fixture.physics.character_ground(character) == physics::ground_state::ON_GROUND);
        const math::vec3 before = offset_on(fixture, character, moving);

        SUBCASE("the platform moves sideways") {
            ride(fixture, moving, 60);
            CHECK(fixture.position_of(moving.entity).x == doctest::Approx(2.0f).epsilon(0.01));
            CHECK(testing::approx_equal(offset_on(fixture, character, moving), before, 0.01f));
            CHECK(controller_of(fixture, character).ground == physics::ground_state::ON_GROUND);
            CHECK(testing::approx_equal(controller_of(fixture, character).velocity, math::vec3(0.0f), 1.0e-4f));
        }
        SUBCASE("the platform sinks") {
            ride(fixture, moving, 60, math::vec3(0.0f, -1.0f, 0.0f));
            CHECK(fixture.position_of(moving.entity).y == doctest::Approx(-1.25f).epsilon(0.01));
            CHECK(testing::approx_equal(offset_on(fixture, character, moving), before, 0.01f));
            CHECK(controller_of(fixture, character).ground == physics::ground_state::ON_GROUND);
            CHECK(testing::approx_equal(controller_of(fixture, character).velocity, math::vec3(0.0f), 1.0e-4f));
        }
        SUBCASE("the platform rises, and its vertical velocity comes on top of the parent's motion") {
            // The documented limit (character_controller.h): the vertical velocity of the ground is not left out
            // in the step after a teleport, so the character is thrown a few centimetres up, falls back and is
            // thrown again. It neither sinks into the platform nor flies away.
            f32 lowest = 0.0f;
            f32 highest = 0.0f;
            u32 airborne = 0;
            for (u32 step = 0; step < 90; ++step) {
                CAPTURE(step);
                step_platform(fixture, moving, math::vec3(0.0f, 1.0f, 0.0f));
                const f32 above = offset_on(fixture, character, moving).y - before.y;
                lowest = std::min(lowest, above);
                highest = std::max(highest, above);
                airborne += controller_of(fixture, character).ground == physics::ground_state::IN_AIR ? 1u : 0u;
            }
            CHECK(fixture.position_of(moving.entity).y == doctest::Approx(1.25f).epsilon(0.01));
            // Measured: one step of the platform (1.7 cm) below at the start, hops of 6 cm, in the air in 78
            // of the 90 steps.
            CHECK(lowest > -0.03f);
            CHECK(highest > 0.02f);
            CHECK(highest < 0.2f);
            CHECK(airborne > 30);
        }
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("character_controller - a character on a turning platform goes round with it") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        const moving_platform turning = spawn_platform(fixture, platform_drive::VELOCITY);
        const math::vec3 start = math::vec3(3.0f, 0.0f, 0.0f);
        const ecs::entity character = fixture.spawn_character(start);
        fixture.run_steps(10);
        REQUIRE(fixture.physics.character_ground(character) == physics::ground_state::ON_GROUND);

        // One radian in a second about the vertical axis through the platform's centre.
        CONJURE_REQUIRE_OK(fixture.physics.set_angular_velocity(turning.entity, math::vec3(0.0f, 1.0f, 0.0f)));
        fixture.run_steps(60);
        const std::optional<math::transform> platformPose = fixture.physics.body_pose(turning.entity);
        REQUIRE(platformPose.has_value());
        const math::vec3 expected = platformPose->rotation * start;
        CHECK(std::abs(expected.z) > 2.0f);
        const math::vec3 position = fixture.position_of(character);
        CAPTURE(position);
        CAPTURE(expected);
        CHECK(testing::approx_equal(math::vec3(position.x, 0.0f, position.z), expected, 0.05f));
        // The ground's velocity under the character changes direction every step; its own stays zero.
        const physics::character_controller &controller = controller_of(fixture, character);
        CHECK(testing::approx_equal(controller.velocity, math::vec3(0.0f), 1.0e-4f));
        CHECK(controller.ground == physics::ground_state::ON_GROUND);
    }

    TEST_CASE("character_controller - a character rebuilt while it rides a platform stays carried") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        const moving_platform moving = spawn_platform(fixture, platform_drive::TRANSFORM);
        const ecs::entity character = fixture.spawn_character(math::vec3(0.0f));
        fixture.run_steps(10);
        ride(fixture, moving, 20);
        const math::vec3 before = offset_on(fixture, character, moving);

        // An authored field rebuilds the character in place; the new one knows its ground only after its first
        // update, and that step still carries it with what the platform gave it.
        physics::character_controller *controller = fixture.world.get<physics::character_controller>(character);
        REQUIRE(controller != nullptr);
        controller->mass = 90.0f;
        ride(fixture, moving, 40);
        CHECK(testing::approx_equal(offset_on(fixture, character, moving), before, 0.01f));
        CHECK(controller_of(fixture, character).ground == physics::ground_state::ON_GROUND);
        CHECK(testing::approx_equal(controller_of(fixture, character).velocity, math::vec3(0.0f), 1.0e-4f));
        CHECK(fixture.physics.stats().characters == 1);
    }

    TEST_CASE("character_controller - a character turned on a moving platform stays carried") {
        // A rotation written into local_transform is how gameplay turns a character. Treated like a teleport it
        // would end the carrying, and a character that turns in every step would be left behind by the platform.
        for_each_platform_drive([](platform_drive drive) {
            core::jobs::job_system jobs = {};
            physics_fixture fixture(jobs);
            const moving_platform moving = spawn_platform(fixture, drive);
            const ecs::entity character = fixture.spawn_character(math::vec3(0.0f));
            fixture.run_steps(10);
            REQUIRE(fixture.physics.character_ground(character) == physics::ground_state::ON_GROUND);
            const math::vec3 before = offset_on(fixture, character, moving);

            const math::vec3 up = math::vec3(0.0f, 1.0f, 0.0f);
            for (u32 step = 0; step < 60; ++step) {
                // One degree further in every step.
                scene::local_transform *local = fixture.world.get<scene::local_transform>(character);
                REQUIRE(local != nullptr);
                local->rotation = glm::angleAxis(math::radians(static_cast<f32>(step + 1)), up);
                step_platform(fixture, moving, PLATFORM_VELOCITY);
                CAPTURE(step);
                CHECK(testing::approx_equal(controller_of(fixture, character).velocity, math::vec3(0.0f), 1.0e-4f));
            }
            CHECK(fixture.position_of(moving.entity).x == doctest::Approx(2.0f).epsilon(0.01));
            CHECK(testing::approx_equal(offset_on(fixture, character, moving), before, 0.01f));
            CHECK(controller_of(fixture, character).ground == physics::ground_state::ON_GROUND);
            CHECK(controller_of(fixture, character).groundEntity == moving.entity);
            // The turns reached the body, and the pull left them in the transform.
            const std::optional<math::transform> pose = fixture.physics.body_pose(character);
            REQUIRE(pose.has_value());
            const math::quat turned = glm::angleAxis(math::radians(60.0f), up);
            CHECK(math::same_rotation(pose->rotation, turned, 1.0e-4f));
            const scene::local_transform *local = fixture.world.get<scene::local_transform>(character);
            REQUIRE(local != nullptr);
            CHECK(math::same_rotation(local->rotation, turned, 1.0e-4f));
            CONJURE_CHECK_OK(fixture.physics.validate());
        });
    }

    TEST_CASE("character_controller - a character on a rising and a sinking platform stays on it") {
        // The vertical part is not carried like the horizontal one: with APPLY_GRAVITY the step sets it to the
        // ground's, read from the ground's body as the step starts, and the component reads it back.
        for_each_platform_drive([](platform_drive drive) {
            core::jobs::job_system jobs = {};
            physics_fixture fixture(jobs);
            const moving_platform lift = spawn_platform(fixture, drive);
            const ecs::entity character = fixture.spawn_character(math::vec3(0.0f));
            fixture.run_steps(10);
            REQUIRE(fixture.physics.character_ground(character) == physics::ground_state::ON_GROUND);
            const math::vec3 before = offset_on(fixture, character, lift);

            // What the lift does, what velocity.y reads on it and how far above its place the character rides.
            math::vec3 velocity = math::vec3(0.0f);
            f32 reads = 0.0f;
            f32 behind = 0.0f;
            SUBCASE("rising") {
                velocity = math::vec3(0.0f, 1.0f, 0.0f);
                reads = 1.0f;
            }
            SUBCASE("rising and moving sideways at once") {
                velocity = math::vec3(2.0f, 1.0f, 0.0f);
                reads = 1.0f;
            }
            SUBCASE("sinking slower than the jump threshold of 0.1 m/s") {
                velocity = math::vec3(0.0f, -0.05f, 0.0f);
                reads = -0.05f;
            }
            SUBCASE("sinking faster than that: STICK_TO_FLOOR steps the character down after the lift") {
                // Standing still on ground that drops away at 1 m/s is, to the vertical rule, moving upwards
                // against the ground: a jump, which the rule leaves alone. The flag brings the character down
                // to the place the lift had one step earlier, and its velocity goes on reading zero.
                velocity = math::vec3(0.0f, -1.0f, 0.0f);
                reads = 0.0f;
                behind = 1.0f * STEP;
            }
            for (u32 step = 0; step < 60; ++step) {
                step_platform(fixture, lift, velocity);
                CAPTURE(step);
                const physics::character_controller &controller = controller_of(fixture, character);
                CHECK(controller.ground == physics::ground_state::ON_GROUND);
                CHECK(controller.groundEntity == lift.entity);
            }
            const math::vec3 expected = before + math::vec3(0.0f, behind, 0.0f);
            CHECK(testing::approx_equal(offset_on(fixture, character, lift), expected, 2.0e-3f));
            // Only the horizontal part is taken out again; the vertical part reads as the step set it.
            const physics::character_controller &controller = controller_of(fixture, character);
            CHECK(std::abs(controller.velocity.x) < 1.0e-4f);
            CHECK(std::abs(controller.velocity.z) < 1.0e-4f);
            CHECK(std::abs(controller.velocity.y - reads) < 1.0e-3f);
            CONJURE_CHECK_OK(fixture.physics.validate());
        });
    }

    TEST_CASE("character_controller - a jump off a moving platform onto a steep slope ends what the platform gave it") {
        // In the air the character keeps the platform's speed. Kept on ground that does not carry it, that speed
        // would push it along the slope, and where the step cancels the push the pull would still subtract it.
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        const moving_platform moving = spawn_platform(fixture, platform_drive::TRANSFORM);
        const ecs::entity character = fixture.spawn_character(math::vec3(0.0f));
        fixture.run_steps(10);
        // Towards the slope and along it at once: what the slope does not block would show as a slide.
        const math::vec3 velocity = math::vec3(2.0f, 0.0f, 1.0f);
        ride(fixture, moving, 10, velocity);
        // A static slope of 60 degrees whose foot crosses the platform's top a metre ahead of the character: at
        // 2 m/s the jump meets it about a metre up, on the way down.
        const ecs::entity slope = spawn_slope(fixture, 60.0f);
        scene::local_transform *slopeLocal = fixture.world.get<scene::local_transform>(slope);
        REQUIRE(slopeLocal != nullptr);
        slopeLocal->position.x += fixture.position_of(character).x + 1.0f;

        physics::character_controller *jumping = fixture.world.get<physics::character_controller>(character);
        REQUIRE(jumping != nullptr);
        jumping->velocity.y = 5.0f;
        u32 airborne = 0;
        u32 onSlope = 0;
        for (u32 step = 0; step < 90; ++step) {
            const physics::ground_state atStart = controller_of(fixture, character).ground;
            const math::vec3 positionBefore = fixture.position_of(character);
            step_platform(fixture, moving, velocity);
            const physics::character_controller &controller = controller_of(fixture, character);
            if (atStart == physics::ground_state::IN_AIR) {
                ++airborne;
                continue;
            }
            if (atStart == physics::ground_state::ON_GROUND) {
                continue;
            }
            // A step that starts on the slope: ON_STEEP_GROUND, or NOT_SUPPORTED at its edge.
            ++onSlope;
            CAPTURE(step);
            CHECK(std::abs(fixture.position_of(character).z - positionBefore.z) < 1.0e-3f);
            CHECK(std::abs(controller.velocity.x) < 1.0e-3f);
            CHECK(std::abs(controller.velocity.z) < 1.0e-3f);
        }
        // Measured: 43 steps in the air, 23 on the slope.
        CHECK(airborne > 20);
        CHECK(onSlope > 5);
        // Slid down the slope, it stands on the platform again.
        const physics::character_controller &landed = controller_of(fixture, character);
        CHECK(landed.ground == physics::ground_state::ON_GROUND);
        CHECK(landed.groundEntity == moving.entity);
    }

    TEST_CASE("character_controller - a character standing on a sliding dynamic body is carried with it") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        // A heavy slab on a floor without friction keeps the speed it is given.
        physics::physics_material ice = {};
        ice.friction = 0.0f;
        const ecs::entity ground = fixture.spawn_ground();
        CONJURE_REQUIRE_OK(fixture.world.add<physics::physics_material>(ground, ice));
        const ecs::entity slab = fixture.create_at(math::vec3(0.0f, 0.25f, 0.0f));
        physics::rigid_body body = {};
        body.mass = 5000.0f;
        body.linearDamping = 0.0f;
        body.flags = physics::rigid_body_flags::LOCK_ROTATION;
        CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(slab, body));
        physics::box_collider collider = {};
        collider.halfExtents = math::vec3(10.0f, 0.25f, 4.0f);
        CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(slab, collider));
        CONJURE_REQUIRE_OK(fixture.world.add<physics::physics_material>(slab, ice));
        const ecs::entity character = fixture.spawn_character(math::vec3(0.0f, 0.5f, 0.0f));
        fixture.run_steps(20);
        REQUIRE(controller_of(fixture, character).ground == physics::ground_state::ON_GROUND);
        REQUIRE(controller_of(fixture, character).groundEntity == slab);
        const math::vec3 before = fixture.position_of(character) - fixture.position_of(slab);

        CONJURE_REQUIRE_OK(fixture.physics.set_linear_velocity(slab, PLATFORM_VELOCITY));
        for (u32 step = 0; step < 60; ++step) {
            fixture.run_step();
            CAPTURE(step);
            const physics::character_controller &controller = controller_of(fixture, character);
            CHECK(controller.ground == physics::ground_state::ON_GROUND);
        }
        CHECK(fixture.position_of(slab).x > 1.5f);
        const math::vec3 offset = fixture.position_of(character) - fixture.position_of(slab);
        CHECK(testing::approx_equal(offset, before, 0.01f));
        const physics::character_controller &controller = controller_of(fixture, character);
        CHECK(controller.groundEntity == slab);
        CHECK(std::abs(controller.velocity.x) < 1.0e-3f);
        CHECK(std::abs(controller.velocity.z) < 1.0e-3f);
    }

    TEST_CASE("character_controller - a character without APPLY_GRAVITY is carried while it presses on the platform") {
        // Carrying asks for ON_GROUND at the start of the step, not for the flag. Without gravity nothing but
        // the character's own velocity keeps it on the ground.
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        const moving_platform moving = spawn_platform(fixture, platform_drive::TRANSFORM);
        physics::character_controller settings = {};
        settings.flags = physics::character_flags::STICK_TO_FLOOR | physics::character_flags::WALK_STAIRS;
        settings.velocity = math::vec3(0.0f, -1.0f, 0.0f);
        const ecs::entity character = fixture.spawn_character(math::vec3(0.0f), settings);
        fixture.run_steps(10);
        REQUIRE(fixture.physics.character_ground(character) == physics::ground_state::ON_GROUND);
        const math::vec3 before = offset_on(fixture, character, moving);

        ride(fixture, moving, 60);
        CHECK(testing::approx_equal(offset_on(fixture, character, moving), before, 0.01f));
        const physics::character_controller &controller = controller_of(fixture, character);
        CHECK(controller.ground == physics::ground_state::ON_GROUND);
        // The velocity it was given is still its own: the pull took the platform's share out again.
        CHECK(testing::approx_equal(controller.velocity, math::vec3(0.0f, -1.0f, 0.0f), 1.0e-4f));
    }

    TEST_CASE("character_controller - a teleport off a rising platform keeps the platform's vertical velocity") {
        // The limit of 'a teleport ends the carrying': only the horizontal part is carried and ended. The
        // vertical velocity of a grounded character is the ground's and sits in its component, and the step
        // after the teleport still takes the character for standing where it stood.
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        const moving_platform lift = spawn_platform(fixture, platform_drive::TRANSFORM);
        const ecs::entity character = fixture.spawn_character(math::vec3(0.0f));
        fixture.run_steps(10);
        const math::vec3 rising = math::vec3(2.0f, 1.0f, 0.0f);
        ride(fixture, lift, 20, rising);
        REQUIRE(controller_of(fixture, character).groundEntity == lift.entity);
        REQUIRE(controller_of(fixture, character).velocity.y == doctest::Approx(rising.y).epsilon(0.01));

        const math::vec3 target = math::vec3(100.0f, 50.0f, 0.0f);
        SUBCASE("through the teleport command") {
            math::transform pose = {};
            pose.position = target;
            CONJURE_REQUIRE_OK(fixture.physics.teleport(character, pose));
        }
        SUBCASE("through its local_transform") {
            scene::local_transform *local = fixture.world.get<scene::local_transform>(character);
            REQUIRE(local != nullptr);
            local->position = target;
        }
        // The step after the teleport: nothing of the lift's 2 m/s sideways, all of its 1 m/s upwards, no gravity.
        step_platform(fixture, lift, rising);
        CHECK(std::abs(fixture.position_of(character).x - target.x) < 1.0e-3f);
        CHECK(fixture.position_of(character).y == doctest::Approx(target.y + rising.y * STEP).epsilon(1.0e-5));
        CHECK(std::abs(controller_of(fixture, character).velocity.x) < 1.0e-4f);
        CHECK(controller_of(fixture, character).velocity.y == doctest::Approx(rising.y).epsilon(0.01));
        CHECK(controller_of(fixture, character).ground == physics::ground_state::IN_AIR);
        // From then on it falls, starting from that velocity.
        step_platform(fixture, lift, rising);
        CHECK(controller_of(fixture, character).velocity.y == doctest::Approx(rising.y - GRAVITY * STEP).epsilon(0.01));
        CHECK(std::abs(fixture.position_of(character).x - target.x) < 1.0e-3f);
    }
}
