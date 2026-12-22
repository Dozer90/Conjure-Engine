#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/approx.h"
#include "conjure/testing/doctest.h"
#include "physics_test_fixture.h"

#include "conjure/core/math/transform.h"
#include "conjure/core/string_id.h"
#include "conjure/ecs/archetype.h"
#include "conjure/physics/components.h"
#include "conjure/physics/queries.h"
#include "conjure/scene/components.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <optional>
#include <span>
#include <vector>

using namespace conjure;
using namespace physics_test;

namespace {

    /// <summary>
    /// The local_transform column version of the chunk holding 'entity'.
    /// </summary>
    [[nodiscard]] u64 transform_column_version(physics_fixture &fixture, ecs::entity entity) {
        const ecs::component_id id = fixture.registry.id_of<scene::local_transform>();
        for (const ecs::archetype *archetype : fixture.world.archetypes()) {
            if (!archetype->has(id)) {
                continue;
            }
            for (u32 chunk = 0; chunk < archetype->chunk_count(); ++chunk) {
                for (const ecs::entity candidate : archetype->chunk_entities(chunk)) {
                    if (candidate == entity) {
                        return archetype->chunk_column_version(chunk, id);
                    }
                }
            }
        }
        return 0;
    }

    /// <summary>
    /// Where a small probe sphere is put, from the body's centre, and how many bodies it finds ahead of an
    /// edit and in the step that follows it.
    /// </summary>
    struct edit_probe {
        math::vec3 at = math::vec3(0.0f);
        u32 before = 0;
        u32 after = 1;
    };

    /// <summary>
    /// One field written into a collider of a live DYNAMIC body, and a probe that tells the result. The body
    /// is the same one throughout.
    /// </summary>
    template <typename Collider, typename Edit>
    void check_live_collider_edit(const Collider &initial, Edit &&edit, const edit_probe &probe) {
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = test_settings();
        settings.gravity = math::vec3(0.0f);
        physics_fixture fixture(jobs, settings);
        const math::vec3 centre = math::vec3(0.0f, 5.0f, 0.0f);
        const ecs::entity entity = fixture.create_at(centre);
        CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(entity));
        CONJURE_REQUIRE_OK(fixture.world.add<Collider>(entity, initial));
        fixture.run_step();
        REQUIRE(fixture.physics.has_body(entity));
        std::array<ecs::entity, 2> out = {};
        REQUIRE(fixture.physics.overlap_sphere(centre + probe.at, 0.05f, out) == probe.before);

        Collider *collider = fixture.world.get<Collider>(entity);
        REQUIRE(collider != nullptr);
        edit(*collider);
        fixture.run_step();
        CHECK(fixture.physics.overlap_sphere(centre + probe.at, 0.05f, out) == probe.after);
        CHECK(fixture.physics.has_body(entity));
        CHECK(fixture.physics.body_count() == 1);
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    /// <summary>
    /// Chunks of the archetypes the pull visits in parallel: those holding rigid_body, interpolated_transform
    /// and local_transform without a scene::parent (parented rows are written by the serial tail).
    /// </summary>
    [[nodiscard]] u32 parallel_pull_chunk_count(physics_fixture &fixture) {
        const ecs::component_id body = fixture.registry.id_of<physics::rigid_body>();
        const ecs::component_id interpolated = fixture.registry.id_of<scene::interpolated_transform>();
        const ecs::component_id local = fixture.registry.id_of<scene::local_transform>();
        const ecs::component_id parent = fixture.registry.id_of<scene::parent>();
        u32 count = 0;
        for (const ecs::archetype *archetype : fixture.world.archetypes()) {
            if (archetype->has(body) && archetype->has(interpolated) && archetype->has(local)
              && !archetype->has(parent)) {
                count += archetype->chunk_count();
            }
        }
        return count;
    }
}

TEST_SUITE("physics/component_sync") {

    TEST_CASE("component_sync - a dynamic body under a rotated parent writes a consistent local_transform") {
        for_each_job_mode([](core::jobs::job_system &jobs) {
            physics::physics_settings settings = test_settings();
            settings.gravity = math::vec3(0.0f);
            physics_fixture fixture(jobs, settings);
            const ecs::entity parent = fixture.create_at(math::vec3(10.0f, 0.0f, 0.0f));
            scene::local_transform *parentLocal = fixture.world.get<scene::local_transform>(parent);
            REQUIRE(parentLocal != nullptr);
            parentLocal->rotation = glm::angleAxis(1.0f, math::vec3(0.0f, 1.0f, 0.0f));
            const ecs::entity child = fixture.spawn_box(math::vec3(0.0f, 2.0f, 0.0f));
            scene::parent link = {};
            link.value = parent;
            CONJURE_REQUIRE_OK(fixture.world.add<scene::parent>(child, link));
            fixture.run_step();
            CONJURE_REQUIRE_OK(fixture.physics.set_linear_velocity(child, math::vec3(0.0f, 0.0f, 1.0f)));
            fixture.run_steps(30);

            const std::optional<math::transform> pose = fixture.physics.body_pose(child);
            REQUIRE(pose.has_value());
            const scene::local_transform *childLocal = fixture.world.get<scene::local_transform>(child);
            REQUIRE(childLocal != nullptr);
            const math::transform composed = parentLocal->to_transform() * childLocal->to_transform();
            CHECK(testing::approx_equal(composed.position, pose->position, 1.0e-4f));
            CHECK(testing::approx_equal(composed.rotation, pose->rotation, 1.0e-4f));
            CHECK(pose->position.z > 0.4f);
            // The parent's own transform is untouched.
            CHECK(parentLocal->position == math::vec3(10.0f, 0.0f, 0.0f));
        });
    }

    TEST_CASE("component_sync - sleeping bodies are not written") {
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = test_settings();
        settings.timeBeforeSleepSeconds = 0.1f;
        physics_fixture fixture(jobs, settings);
        (void)fixture.spawn_ground();
        std::vector<ecs::entity> boxes = {};
        for (u32 index = 0; index < 8; ++index) {
            boxes.push_back(fixture.spawn_box(math::vec3(static_cast<f32>(index) * 2.0f, 0.5f, 0.0f)));
        }
        fixture.run_steps(240);
        for (const ecs::entity box : boxes) {
            CAPTURE(box);
            CHECK(fixture.settled(box));
        }
        CHECK(fixture.physics.active_body_count() == 0);
        const u64 version = transform_column_version(fixture, boxes[0]);
        fixture.run_steps(10);
        CHECK(transform_column_version(fixture, boxes[0]) == version);
        const physics::rigid_body *pulled = fixture.world.get<physics::rigid_body>(boxes[0]);
        REQUIRE(pulled != nullptr);
        CHECK(pulled->isSleeping);
        // Waking one box writes again.
        CONJURE_REQUIRE_OK(fixture.physics.wake(boxes[0]));
        fixture.run_steps(2);
        CHECK(transform_column_version(fixture, boxes[0]) > version);
    }

    TEST_CASE("component_sync - a teleport through local_transform is detected while the pull's own write is not") {
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = test_settings();
        settings.gravity = math::vec3(0.0f);
        physics_fixture fixture(jobs, settings);
        const ecs::entity box = fixture.spawn_box(math::vec3(0.0f, 5.0f, 0.0f));
        fixture.run_step();
        CONJURE_REQUIRE_OK(fixture.physics.set_linear_velocity(box, math::vec3(1.0f, 0.0f, 0.0f)));
        fixture.run_steps(30);
        // The pull wrote local_transform every step; the body kept its velocity (no teleport reset).
        const physics::rigid_body *moving = fixture.world.get<physics::rigid_body>(box);
        REQUIRE(moving != nullptr);
        CHECK(moving->linearVelocity.x == doctest::Approx(1.0f).epsilon(0.05));
        CHECK(fixture.position_of(box).x == doctest::Approx(0.5f).epsilon(0.1));

        scene::local_transform *local = fixture.world.get<scene::local_transform>(box);
        REQUIRE(local != nullptr);
        local->position = math::vec3(-20.0f, 5.0f, 0.0f);
        fixture.run_step();
        // Teleported; the velocity survives a transform teleport (only teleport() resets it).
        CHECK(fixture.position_of(box).x == doctest::Approx(-20.0f + 1.0f * STEP).epsilon(0.05));
        const scene::interpolated_transform *interpolated = fixture.world.get<scene::interpolated_transform>(box);
        REQUIRE(interpolated != nullptr);
        CHECK(interpolated->previous.position.x == doctest::Approx(-20.0f).epsilon(0.01));
    }

    TEST_CASE("regression - code sweep F213 a half degree turn written into local_transform reaches the body") {
        // The push compared rotations with a cosine tolerance of 1e-4, which is 1.6 degrees: a smaller turn
        // written into local_transform never reached Jolt, and the next pull wrote the old rotation back over
        // it. The tolerance is now 1e-4 per quaternion component, some 0.01 to 0.02 degrees.
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = test_settings();
        settings.gravity = math::vec3(0.0f);
        physics_fixture fixture(jobs, settings);
        const math::quat halfDegree = glm::angleAxis(math::radians(0.5f), math::vec3(0.0f, 1.0f, 0.0f));
        ecs::entity edited = {};
        ecs::entity body = {};
        SUBCASE("a root body") {
            body = fixture.spawn_box(math::vec3(0.0f, 5.0f, 0.0f));
            edited = body;
        }
        SUBCASE("a static body") {
            body = fixture.spawn_box(math::vec3(0.0f, 5.0f, 0.0f), physics::motion_type::STATIC);
            edited = body;
        }
        SUBCASE("a body under a parent") {
            const ecs::entity parent = fixture.create_at(math::vec3(3.0f, 0.0f, 0.0f));
            body = fixture.spawn_box(math::vec3(0.0f, 5.0f, 0.0f));
            scene::parent link = {};
            link.value = parent;
            CONJURE_REQUIRE_OK(fixture.world.add<scene::parent>(body, link));
            edited = body;
        }
        SUBCASE("the parent of a body at its origin") {
            // The body sits on the parent's origin, so the parent's turn changes its rotation and nothing else.
            const ecs::entity parent = fixture.create_at(math::vec3(3.0f, 5.0f, 0.0f));
            body = fixture.spawn_box(math::vec3(0.0f));
            scene::parent link = {};
            link.value = parent;
            CONJURE_REQUIRE_OK(fixture.world.add<scene::parent>(body, link));
            edited = parent;
        }
        SUBCASE("a character") {
            body = fixture.spawn_character(math::vec3(0.0f, 5.0f, 0.0f));
            edited = body;
        }
        fixture.run_steps(2);
        const std::optional<math::transform> before = fixture.physics.body_pose(body);
        REQUIRE(before.has_value());
        REQUIRE(testing::approx_equal(before->rotation, math::quat(1.0f, 0.0f, 0.0f, 0.0f), 1.0e-6f));

        scene::local_transform *local = fixture.world.get<scene::local_transform>(edited);
        REQUIRE(local != nullptr);
        local->rotation = halfDegree;
        fixture.physics.push_transforms(STEP);
        const std::optional<math::transform> after = fixture.physics.body_pose(body);
        REQUIRE(after.has_value());
        CHECK(testing::approx_equal(after->rotation, halfDegree, 1.0e-5f));
        CHECK(testing::approx_equal(after->position, before->position, 1.0e-5f));
    }

    TEST_CASE("component_sync - a scale change rebuilds the shape") {
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = test_settings();
        settings.gravity = math::vec3(0.0f);
        physics_fixture fixture(jobs, settings);
        const ecs::entity box = fixture.spawn_box(math::vec3(0.0f, 5.0f, 0.0f));
        fixture.run_step();
        std::array<ecs::entity, 2> out = {};
        CHECK(fixture.physics.overlap_sphere(math::vec3(0.0f, 5.0f, 1.8f), 0.05f, out) == 0);
        scene::local_transform *local = fixture.world.get<scene::local_transform>(box);
        REQUIRE(local != nullptr);
        local->scale = math::vec3(4.0f);
        fixture.run_steps(2);
        CHECK(fixture.physics.overlap_sphere(math::vec3(0.0f, 5.0f, 1.8f), 0.05f, out) == 1);
        const scene::interpolated_transform *interpolated = fixture.world.get<scene::interpolated_transform>(box);
        REQUIRE(interpolated != nullptr);
        CHECK(interpolated->current.scale == math::vec3(4.0f));
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("regression - review 10 parented bodies and characters follow a moved parent") {
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = test_settings();
        settings.gravity = math::vec3(0.0f);
        physics_fixture fixture(jobs, settings);
        const ecs::entity parent = fixture.create_at(math::vec3(0.0f));
        const ecs::entity wall = fixture.spawn_box(math::vec3(0.0f, 0.0f, 0.0f), physics::motion_type::STATIC);
        const ecs::entity crate = fixture.spawn_box(math::vec3(0.0f, 3.0f, 0.0f));
        const ecs::entity character = fixture.spawn_character(math::vec3(0.0f, 6.0f, 0.0f));
        scene::parent link = {};
        link.value = parent;
        CONJURE_REQUIRE_OK(fixture.world.add<scene::parent>(wall, link));
        CONJURE_REQUIRE_OK(fixture.world.add<scene::parent>(crate, link));
        CONJURE_REQUIRE_OK(fixture.world.add<scene::parent>(character, link));
        fixture.run_steps(2);
        CHECK(fixture.position_of(wall).x == doctest::Approx(0.0f));
        CHECK(fixture.position_of(crate).x == doctest::Approx(0.0f));
        CHECK(fixture.position_of(character).x == doctest::Approx(0.0f));

        // Only the parent's own column changes: the children's chunks are untouched, so the push has
        // to compose parented rows itself.
        scene::local_transform *parentLocal = fixture.world.get<scene::local_transform>(parent);
        REQUIRE(parentLocal != nullptr);
        parentLocal->position.x = 10.0f;
        fixture.run_step();
        CHECK(fixture.position_of(wall).x == doctest::Approx(10.0f));
        CHECK(fixture.position_of(crate).x == doctest::Approx(10.0f).epsilon(1.0e-3));
        CHECK(fixture.position_of(character).x == doctest::Approx(10.0f).epsilon(1.0e-3));
        // The children's local poses stay local: still at the parent's origin.
        CHECK(fixture.transform_position(wall).x == doctest::Approx(0.0f));
        CHECK(fixture.transform_position(crate).x == doctest::Approx(0.0f).epsilon(1.0e-3));
        CHECK(fixture.transform_position(character).x == doctest::Approx(0.0f).epsilon(1.0e-3));
        // A dynamic child is not re-posed every step when nothing moved (its velocity is intact).
        CONJURE_REQUIRE_OK(fixture.physics.set_linear_velocity(crate, math::vec3(0.0f, 0.0f, 1.0f)));
        fixture.run_steps(30);
        CHECK(fixture.position_of(crate).z == doctest::Approx(0.5f).epsilon(0.05));
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("component_sync - the scheduled parallel pull writes what the serial fallback writes") {
        // The same scene in two worlds: one stepped through the physics_world calls (the serial
        // pull_transforms() fallback), one through a scheduler with the registered systems (the PARALLEL
        // pull over chunks, one chunk per job). Jolt is deterministic for any worker count, so every
        // component the pull writes must be bit-identical, the serial tail (parented rows) included.
        // The boxes fill several chunks of one archetype whatever the row size (about 60 rows fit a 16 KiB
        // chunk today, so 400 boxes are 7 chunks) and the scheduled pull really fans out; a scene that shrank
        // to one chunk would take the inline branch of dispatch_chunks and the subcase would stop exercising
        // the worker path.
        constexpr u32 BOX_COUNT = 400;
        for_each_job_mode([](core::jobs::job_system &jobs) {
            physics::physics_settings settings = test_settings();
            settings.allowSleeping = false;
            physics_fixture serial(jobs, settings);
            physics_fixture scheduled(jobs, settings);
            scheduled_physics schedule(scheduled, 1);
            std::vector<ecs::entity> serialEntities = {};
            std::vector<ecs::entity> scheduledEntities = {};
            const auto build = [](physics_fixture &fixture, std::vector<ecs::entity> &entities) {
                (void)fixture.spawn_ground();
                for (u32 index = 0; index < BOX_COUNT; ++index) {
                    const f32 x = static_cast<f32>(index % 20) * 1.1f - 11.0f;
                    const f32 y = 0.5f + static_cast<f32>(index / 20) * 1.1f;
                    entities.push_back(fixture.spawn_box(math::vec3(x, y, 0.0f)));
                }
                const ecs::entity parent = fixture.create_at(math::vec3(20.0f, 0.0f, 0.0f));
                const ecs::entity child = fixture.spawn_box(math::vec3(0.0f, 3.0f, 0.0f));
                scene::parent link = {};
                link.value = parent;
                CONJURE_REQUIRE_OK(fixture.world.add<scene::parent>(child, link));
                entities.push_back(child);
            };
            build(serial, serialEntities);
            build(scheduled, scheduledEntities);
            REQUIRE(serialEntities.size() == scheduledEntities.size());

            // The first pull of the scheduled path can lag one step (interpolated_transform arrives through
            // the stage's command buffer), so the poses are compared once both previous and current are
            // steps of the same simulation.
            serial.run_steps(40);
            schedule.run_steps(40);
            REQUIRE(serial.physics.body_count() == scheduled.physics.body_count());
            const u32 chunkCount = parallel_pull_chunk_count(scheduled);
            CAPTURE(chunkCount);
            CHECK(chunkCount > 1);

            u32 moved = 0;
            for (usize index = 0; index < serialEntities.size(); ++index) {
                CAPTURE(index);
                const ecs::entity a = serialEntities[index];
                const ecs::entity b = scheduledEntities[index];
                const scene::local_transform *localA = serial.world.get<scene::local_transform>(a);
                const scene::local_transform *localB = scheduled.world.get<scene::local_transform>(b);
                const scene::interpolated_transform *lerpA = serial.world.get<scene::interpolated_transform>(a);
                const scene::interpolated_transform *lerpB = scheduled.world.get<scene::interpolated_transform>(b);
                const physics::rigid_body *bodyA = serial.world.get<physics::rigid_body>(a);
                const physics::rigid_body *bodyB = scheduled.world.get<physics::rigid_body>(b);
                REQUIRE(localA != nullptr);
                REQUIRE(localB != nullptr);
                REQUIRE(lerpA != nullptr);
                REQUIRE(lerpB != nullptr);
                REQUIRE(bodyA != nullptr);
                REQUIRE(bodyB != nullptr);
                // The transforms are padding-free floats; rigid_body carries padding, so its own ==.
                CHECK(std::memcmp(localA, localB, sizeof(scene::local_transform)) == 0);
                CHECK(std::memcmp(lerpA, lerpB, sizeof(scene::interpolated_transform)) == 0);
                CHECK(*bodyA == *bodyB);
                if (lerpA->current.position != lerpA->previous.position) {
                    ++moved;
                }
            }
            // The scene is still settling after 40 steps: the comparison covered written rows, not idle ones.
            CHECK(moved > 0);
        });
    }

    TEST_CASE("component_sync - the scheduled pull over 2000 bodies allocates nothing after warm-up, 0 and 4 workers") {
        // The design's allocation gate (08_testing.md 7.1, physics.sync_10k: 0) on the path the engine
        // takes, at a body count that keeps the default run short: 2,000 bodies fill some 35 chunks, enough to
        // prove the chunk pass and its fan-out allocation-free. The 10,000-body figure is the [slow] case
        // of slow/test_component_sync_10k.cpp and the benchmark physics.sync_10k.
        for_each_job_mode([](core::jobs::job_system &jobs) {
            check_pull_allocation_free(jobs, 2000);
        });
    }

    TEST_CASE("component_sync - pull over 2000 sleeping bodies allocates nothing [bench]") {
        for_each_job_mode([](core::jobs::job_system &jobs) {
            physics::physics_settings settings = test_settings();
            settings.timeBeforeSleepSeconds = 0.1f;
            physics_fixture fixture(jobs, settings);
            (void)fixture.spawn_ground();
            for (u32 index = 0; index < 2000; ++index) {
                const f32 x = static_cast<f32>(index % 45) * 2.0f - 44.0f;
                const f32 z = static_cast<f32>(index / 45) * 2.0f - 44.0f;
                (void)fixture.spawn_box(math::vec3(x, 0.5f, z));
            }
            fixture.run_steps(120);
            CHECK(fixture.physics.active_body_count() == 0);
            testing::allocation_scope scope = {};
            fixture.physics.pull_transforms();
            const u64 allocations = scope.allocation_count();
            CHECK(allocations == 0);
            // Informative only (14_physics.md 10): timing gates belong to the benchmark physics.sync_10k.
            MESSAGE("pull over 2000 sleeping bodies: " << fixture.physics.stats().pullMicroseconds << " us");
        });
    }

    TEST_CASE("component_sync - a new dynamic body and character start interpolating from their spawn pose") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        const ecs::entity box = fixture.spawn_box(math::vec3(40.0f, 2.0f, 0.0f));
        const ecs::entity character = fixture.spawn_character(math::vec3(5.0f, 0.0f, 3.0f));
        // No step yet: scene propagation already renders both from interpolated_transform alone.
        const scene::interpolated_transform *boxPose = fixture.world.get<scene::interpolated_transform>(box);
        const scene::interpolated_transform *characterPose =
          fixture.world.get<scene::interpolated_transform>(character);
        REQUIRE(boxPose != nullptr);
        REQUIRE(characterPose != nullptr);
        CHECK(boxPose->previous.position == math::vec3(40.0f, 2.0f, 0.0f));
        CHECK(boxPose->current.position == math::vec3(40.0f, 2.0f, 0.0f));
        CHECK(characterPose->previous.position == math::vec3(5.0f, 0.0f, 3.0f));
        CHECK(characterPose->current.position == math::vec3(5.0f, 0.0f, 3.0f));
    }

    TEST_CASE("component_sync - a body that falls asleep has a still interpolated pose") {
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = test_settings();
        settings.timeBeforeSleepSeconds = 0.1f;
        physics_fixture fixture(jobs, settings);
        (void)fixture.spawn_ground();
        const ecs::entity root = fixture.spawn_box(math::vec3(0.0f, 1.0f, 0.0f));
        // The parented box is written by the serial tail of the pull rather than the chunk pass.
        const ecs::entity holder = fixture.create_at(math::vec3(5.0f, 0.0f, 0.0f));
        const ecs::entity child = fixture.spawn_box(math::vec3(0.0f, 1.0f, 0.0f));
        scene::parent link = {};
        link.value = holder;
        CONJURE_REQUIRE_OK(fixture.world.add<scene::parent>(child, link));
        fixture.run_steps(240);
        for (const ecs::entity box : {root, child}) {
            CAPTURE(box);
            REQUIRE(fixture.settled(box));
            const scene::interpolated_transform *interpolated = fixture.world.get<scene::interpolated_transform>(box);
            REQUIRE(interpolated != nullptr);
            CHECK(interpolated->previous.position == interpolated->current.position);
            CHECK(interpolated->previous.rotation == interpolated->current.rotation);
        }
    }

    TEST_CASE("component_sync - a parented body far from the origin is not teleported by the pull round trip") {
        // The pull stores local = parent^-1 * world and the push recomposes it. At 3 km a float step is 2.4e-4 m,
        // so while the solver nudges a resting body every step the recomposed pose can miss the pulled one by more
        // than the absolute teleport tolerance; each such push teleported and woke the body, which never slept.
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = test_settings();
        settings.timeBeforeSleepSeconds = 0.1f;
        physics_fixture fixture(jobs, settings);
        const math::vec3 origin = math::vec3(3000.1f, 0.0f, 3000.2f);
        math::vec3 rest = math::vec3(origin.x, 0.5f, origin.z);
        SUBCASE("the child rests next to its parent") {
            rest = math::vec3(origin.x, 0.5f, origin.z);
        }
        SUBCASE("the child rests near the world origin") {
            rest = math::vec3(0.0f, 0.5f, 0.0f);
        }
        (void)fixture.spawn_box(
          math::vec3(rest.x, -0.5f, rest.z),
          physics::motion_type::STATIC,
          math::vec3(5.0f, 0.5f, 5.0f)
        );
        const ecs::entity parent = fixture.create_at(origin);
        scene::local_transform *parentLocal = fixture.world.get<scene::local_transform>(parent);
        REQUIRE(parentLocal != nullptr);
        parentLocal->rotation = glm::angleAxis(1.3f, glm::normalize(math::vec3(1.0f, 1.0f, 0.0f)));
        math::transform world = {};
        world.position = rest;
        const math::transform childPose = parentLocal->to_transform().inverse() * world;

        const ecs::entity child = fixture.spawn_box(childPose.position);
        scene::local_transform *childLocal = fixture.world.get<scene::local_transform>(child);
        REQUIRE(childLocal != nullptr);
        childLocal->rotation = childPose.rotation;
        scene::parent link = {};
        link.value = parent;
        CONJURE_REQUIRE_OK(fixture.world.add<scene::parent>(child, link));
        fixture.run_steps(240);
        CHECK(fixture.physics.is_sleeping(child));
        const scene::interpolated_transform *interpolated = fixture.world.get<scene::interpolated_transform>(child);
        REQUIRE(interpolated != nullptr);
        CHECK(interpolated->previous.position == interpolated->current.position);
    }

    TEST_CASE("component_sync - a 1 mm edit of a root body far from the origin is still a teleport") {
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = test_settings();
        settings.timeBeforeSleepSeconds = 0.1f;
        physics_fixture fixture(jobs, settings);
        (void)fixture.spawn_box(
          math::vec3(2000.0f, -0.5f, 2000.0f),
          physics::motion_type::STATIC,
          math::vec3(5.0f, 0.5f, 5.0f)
        );
        const ecs::entity box = fixture.spawn_box(math::vec3(2000.0f, 0.5f, 2000.0f));
        fixture.run_steps(240);
        REQUIRE(fixture.settled(box));
        const f32 before = fixture.position_of(box).x;
        scene::local_transform *local = fixture.world.get<scene::local_transform>(box);
        REQUIRE(local != nullptr);
        local->position.x += 0.001f;
        fixture.run_step();
        CHECK(std::abs(fixture.position_of(box).x - before - 0.001f) < 2.5e-4f);
    }

    TEST_CASE("regression - code sweep F058 editing box_collider.halfExtents on a live body rebuilds its shape") {
        // Only an added or removed collider reached the body: a field written into a collider that was already
        // there never did, because nothing compared the collider columns. The push now does, in the push that
        // follows the write.
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = test_settings();
        settings.gravity = math::vec3(0.0f);
        physics_fixture fixture(jobs, settings);
        ecs::entity box = {};
        SUBCASE("a dynamic body") {
            box = fixture.spawn_box(math::vec3(0.0f, 5.0f, 0.0f));
        }
        SUBCASE("a static body") {
            box = fixture.spawn_box(math::vec3(0.0f, 5.0f, 0.0f), physics::motion_type::STATIC);
        }
        SUBCASE("colliders without a rigid_body") {
            box = fixture.create_at(math::vec3(0.0f, 5.0f, 0.0f));
            CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(box, physics::box_collider()));
        }
        fixture.run_step();
        REQUIRE(fixture.physics.has_body(box));
        std::array<ecs::entity, 2> out = {};
        CHECK(fixture.physics.overlap_sphere(math::vec3(0.0f, 5.0f, 1.8f), 0.05f, out) == 0);

        physics::box_collider *collider = fixture.world.get<physics::box_collider>(box);
        REQUIRE(collider != nullptr);
        collider->halfExtents = math::vec3(2.0f);
        fixture.run_step();
        CHECK(fixture.physics.overlap_sphere(math::vec3(0.0f, 5.0f, 1.8f), 0.05f, out) == 1);
        CHECK(fixture.physics.body_count() == 1);
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("regression - code sweep F058 every field of a box, sphere or capsule collider reaches a live body") {
        // One query per collider kind finds the edit and one signature per kind tells it from a stamp without
        // a change, so each kind and each field has its own way to be missed.
        const math::vec3 aside = math::vec3(3.0f, 0.0f, 0.0f);
        const math::quat quarterTurn = glm::angleAxis(math::radians(90.0f), math::vec3(0.0f, 0.0f, 1.0f));
        SUBCASE("box_collider.offset") {
            check_live_collider_edit(
              physics::box_collider(),
              [&](physics::box_collider &box) { box.offset = aside; },
              edit_probe{aside, 0, 1}
            );
        }
        SUBCASE("box_collider.rotation") {
            // A bar along x turns to stand along y.
            physics::box_collider bar = {};
            bar.halfExtents = math::vec3(1.0f, 0.1f, 0.1f);
            check_live_collider_edit(
              bar,
              [&](physics::box_collider &box) { box.rotation = quarterTurn; },
              edit_probe{math::vec3(0.0f, 0.8f, 0.0f), 0, 1}
            );
        }
        SUBCASE("sphere_collider.offset") {
            check_live_collider_edit(
              physics::sphere_collider(),
              [&](physics::sphere_collider &sphere) { sphere.offset = aside; },
              edit_probe{aside, 0, 1}
            );
        }
        SUBCASE("sphere_collider.isTrigger") {
            // A query leaves triggers out unless it asks for them.
            check_live_collider_edit(
              physics::sphere_collider(),
              [](physics::sphere_collider &sphere) { sphere.isTrigger = true; },
              edit_probe{math::vec3(0.0f), 1, 0}
            );
        }
        SUBCASE("capsule_collider.radius") {
            check_live_collider_edit(
              physics::capsule_collider(),
              [](physics::capsule_collider &capsule) { capsule.radius = 1.5f; },
              edit_probe{math::vec3(1.2f, 0.0f, 0.0f), 0, 1}
            );
        }
        SUBCASE("capsule_collider.halfHeight") {
            // A capsule stands along y: its top is halfHeight + radius above its centre.
            check_live_collider_edit(
              physics::capsule_collider(),
              [](physics::capsule_collider &capsule) { capsule.halfHeight = 2.0f; },
              edit_probe{math::vec3(0.0f, 1.8f, 0.0f), 0, 1}
            );
        }
        SUBCASE("capsule_collider.offset") {
            check_live_collider_edit(
              physics::capsule_collider(),
              [&](physics::capsule_collider &capsule) { capsule.offset = aside; },
              edit_probe{aside, 0, 1}
            );
        }
        SUBCASE("capsule_collider.rotation") {
            physics::capsule_collider thin = {};
            thin.radius = 0.2f;
            thin.halfHeight = 1.0f;
            check_live_collider_edit(
              thin,
              [&](physics::capsule_collider &capsule) { capsule.rotation = quarterTurn; },
              edit_probe{math::vec3(1.0f, 0.0f, 0.0f), 0, 1}
            );
        }
        SUBCASE("capsule_collider.isTrigger") {
            check_live_collider_edit(
              physics::capsule_collider(),
              [](physics::capsule_collider &capsule) { capsule.isTrigger = true; },
              edit_probe{math::vec3(0.0f), 1, 0}
            );
        }
    }

    TEST_CASE("regression - code sweep F058 editing physics_material.restitution on a live body reaches Jolt") {
        // A ball falls on a floor, both without bounce (restitution combines as the larger of the two). One of
        // the two surfaces gets bounce through its component while the ball is in the air.
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        const ecs::entity floor = fixture.spawn_ground();
        const ecs::entity ball = fixture.spawn_sphere(math::vec3(0.0f, 3.0f, 0.0f));
        CONJURE_REQUIRE_OK(fixture.world.add<physics::physics_material>(floor, physics::physics_material()));
        CONJURE_REQUIRE_OK(fixture.world.add<physics::physics_material>(ball, physics::physics_material()));
        ecs::entity edited = {};
        SUBCASE("the material of the falling body") {
            edited = ball;
        }
        SUBCASE("the material of a static body") {
            edited = floor;
        }
        SUBCASE("no edit: the ball does not bounce") {
        }
        fixture.run_steps(10);
        REQUIRE(fixture.position_of(ball).y > 2.0f);
        if (!edited.is_null()) {
            physics::physics_material *surface = fixture.world.get<physics::physics_material>(edited);
            REQUIRE(surface != nullptr);
            surface->restitution = 0.9f;
        }
        f32 fastestRise = 0.0f;
        for (u32 step = 0; step < 90; ++step) {
            fixture.run_step();
            const physics::rigid_body *body = fixture.world.get<physics::rigid_body>(ball);
            REQUIRE(body != nullptr);
            fastestRise = std::max(fastestRise, body->linearVelocity.y);
        }
        // It lands at about 7 m/s.
        if (edited.is_null()) {
            CHECK(fastestRise < 0.5f);
        } else {
            CHECK(fastestRise > 4.0f);
        }
    }

    TEST_CASE("regression - code sweep F058 a collider edit under the scheduler reaches the body") {
        // The systems of register_systems, where the scheduler moves the world version between the runs.
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = test_settings();
        settings.gravity = math::vec3(0.0f);
        physics_fixture fixture(jobs, settings);
        scheduled_physics schedule(fixture);
        const ecs::entity ball = fixture.spawn_sphere(math::vec3(0.0f, 5.0f, 0.0f));
        schedule.run_steps(2);
        std::array<ecs::entity, 2> out = {};
        CHECK(fixture.physics.overlap_sphere(math::vec3(0.0f, 5.0f, 1.8f), 0.05f, out) == 0);

        physics::sphere_collider *collider = fixture.world.get<physics::sphere_collider>(ball);
        REQUIRE(collider != nullptr);
        collider->radius = 2.0f;
        schedule.run_step();
        CHECK(fixture.physics.overlap_sphere(math::vec3(0.0f, 5.0f, 1.8f), 0.05f, out) == 1);
    }

    TEST_CASE("regression - code sweep F058 a collider edit rebuilds its own body and no other of the chunk") {
        // Change detection is per chunk: writing one collider stamps the column of every body that shares the
        // chunk. Only the row whose colliders differ is rebuilt; a rebuild wakes its body, so the neighbour
        // that still sleeps was left alone. A collider written with the value it had is no edit either.
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = test_settings();
        settings.timeBeforeSleepSeconds = 0.1f;
        physics_fixture fixture(jobs, settings);
        (void)fixture.spawn_ground();
        const ecs::entity edited = fixture.spawn_box(math::vec3(0.0f, 0.5f, 0.0f));
        const ecs::entity neighbour = fixture.spawn_box(math::vec3(20.0f, 0.5f, 0.0f));
        const ecs::entity rewritten = fixture.spawn_box(math::vec3(-20.0f, 0.5f, 0.0f));
        fixture.run_steps(240);
        REQUIRE(fixture.settled(edited));
        REQUIRE(fixture.settled(neighbour));
        REQUIRE(fixture.settled(rewritten));
        std::array<ecs::entity, 2> out = {};
        CHECK(fixture.physics.overlap_sphere(math::vec3(1.8f, 0.5f, 0.0f), 0.05f, out) == 0);

        physics::box_collider *same = fixture.world.get<physics::box_collider>(rewritten);
        REQUIRE(same != nullptr);
        const physics::box_collider value = *same;
        *same = value;
        physics::box_collider *collider = fixture.world.get<physics::box_collider>(edited);
        REQUIRE(collider != nullptr);
        collider->halfExtents = math::vec3(2.0f, 0.5f, 0.5f);
        fixture.run_step();
        CHECK(fixture.physics.overlap_sphere(math::vec3(1.8f, 0.5f, 0.0f), 0.05f, out) == 1);
        CHECK_FALSE(fixture.physics.is_sleeping(edited));
        CHECK(fixture.physics.is_sleeping(neighbour));
        CHECK(fixture.physics.is_sleeping(rewritten));
    }

    TEST_CASE("regression - code sweep F058 a collider stamped without a change costs the push no allocation") {
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = test_settings();
        settings.gravity = math::vec3(0.0f);
        physics_fixture fixture(jobs, settings);
        const ecs::entity box = fixture.spawn_box(math::vec3(0.0f, 5.0f, 0.0f));
        (void)fixture.spawn_box(math::vec3(5.0f, 5.0f, 0.0f), physics::motion_type::STATIC);
        fixture.run_steps(3);
        // A non-const access stamps the column: the push visits the chunk and finds every collider as it was.
        REQUIRE(fixture.world.get<physics::box_collider>(box) != nullptr);
        CONJURE_CHECK_NO_ALLOCATIONS(fixture.physics.push_transforms(STEP));
    }

    TEST_CASE("regression - code sweep F058 editing a collider's isTrigger on a live body makes it a trigger") {
        // The floor under a resting box becomes a trigger: the box falls through it.
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = test_settings();
        settings.allowSleeping = false;
        physics_fixture fixture(jobs, settings);
        ecs::entity floor = {};
        SUBCASE("a static body") {
            floor = fixture.spawn_ground();
        }
        SUBCASE("colliders without a rigid_body") {
            floor = fixture.create_at(math::vec3(0.0f, -0.5f, 0.0f));
            physics::box_collider slab = {};
            slab.halfExtents = math::vec3(50.0f, 0.5f, 50.0f);
            CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(floor, slab));
        }
        const ecs::entity box = fixture.spawn_box(math::vec3(0.0f, 0.5f, 0.0f));
        fixture.run_steps(30);
        REQUIRE(fixture.position_of(box).y == doctest::Approx(0.5f).epsilon(0.02));
        // A query skips triggers unless it asks for them: the floor is solid here.
        const math::vec3 inFloor = math::vec3(30.0f, -0.5f, 30.0f);
        std::array<ecs::entity, 2> out = {};
        REQUIRE(fixture.physics.overlap_sphere(inFloor, 0.05f, out) == 1);

        physics::box_collider *collider = fixture.world.get<physics::box_collider>(floor);
        REQUIRE(collider != nullptr);
        collider->isTrigger = true;
        fixture.run_step();
        CHECK(fixture.physics.overlap_sphere(inFloor, 0.05f, out) == 0);
        physics::query_filter withTriggers = {};
        withTriggers.includeTriggers = true;
        CHECK(fixture.physics.overlap_sphere(inFloor, 0.05f, out, withTriggers) == 1);
        fixture.run_steps(30);
        CHECK(fixture.position_of(box).y < 0.0f);
        CHECK(fixture.physics.body_count() == 2);
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("regression - code sweep F058 an isTrigger edit wakes the sleeping body it is made on") {
        // Sleeping is on, as it is in a game. The body's shape is one collider at the origin, which the shape
        // cache hands back unchanged, so the rebuild gives Jolt the shape the body already has.
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        const ecs::entity ground = fixture.spawn_ground();
        ecs::entity body = {};
        bool sphere = false;
        SUBCASE("a box") {
            body = fixture.spawn_box(math::vec3(0.0f, 0.5f, 0.0f));
        }
        SUBCASE("a sphere") {
            sphere = true;
            body = fixture.spawn_sphere(math::vec3(0.0f, 0.5f, 0.0f));
        }
        fixture.run_steps(240);
        REQUIRE(fixture.settled(body));
        REQUIRE(fixture.position_of(body).y == doctest::Approx(0.5f).epsilon(0.02));

        if (sphere) {
            physics::sphere_collider *collider = fixture.world.get<physics::sphere_collider>(body);
            REQUIRE(collider != nullptr);
            collider->isTrigger = true;
        } else {
            physics::box_collider *collider = fixture.world.get<physics::box_collider>(body);
            REQUIRE(collider != nullptr);
            collider->isTrigger = true;
        }
        fixture.run_steps(60);
        // A trigger collides with nothing: the body wakes and falls through the floor.
        CHECK_FALSE(fixture.settled(body));
        CHECK(fixture.position_of(body).y < 0.0f);
        CHECK(fixture.physics.has_body(ground));
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("regression - code sweep F058 a sleeping kinematic body made a trigger reports what is inside it") {
        // A kinematic trigger is kept awake so that it sees static and sleeping bodies (contact_events.h). One
        // that was asleep when it became a trigger has to wake for that.
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        const ecs::entity zone =
          fixture.spawn_box(math::vec3(0.0f, 5.0f, 0.0f), physics::motion_type::KINEMATIC, math::vec3(2.0f));
        const ecs::entity post =
          fixture.spawn_box(math::vec3(0.0f, 5.0f, 0.0f), physics::motion_type::STATIC, math::vec3(0.25f));
        bool asleep = false;
        SUBCASE("while it is awake") {
            fixture.run_steps(2);
        }
        SUBCASE("after it fell asleep") {
            asleep = true;
            fixture.run_steps(240);
        }
        REQUIRE(fixture.settled(zone) == asleep);

        physics::box_collider *collider = fixture.world.get<physics::box_collider>(zone);
        REQUIRE(collider != nullptr);
        collider->isTrigger = true;
        trigger_tally tally = {};
        tally.trigger = zone;
        tally.other = post;
        tally.run(fixture, 5);
        CHECK(tally.enters == 1);
        CHECK(tally.exits == 0);
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("regression - code sweep F058 editing physics_material.friction on a live body reaches Jolt") {
        // A box slides over a floor, one of the two surfaces without friction (friction combines as
        // sqrt(f1 * f2)). That surface then gets friction through its component and the box stops. The edited
        // physics_material is on the box, on a static floor, or on a floor made of colliders alone.
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = test_settings();
        settings.allowSleeping = false;
        physics_fixture fixture(jobs, settings);
        ecs::entity floor = {};
        bool editBox = false;
        SUBCASE("the material of the moving body") {
            floor = fixture.spawn_ground();
            editBox = true;
        }
        SUBCASE("the material of a static body") {
            floor = fixture.spawn_ground();
        }
        SUBCASE("the material of colliders without a rigid_body") {
            floor = fixture.create_at(math::vec3(0.0f, -0.5f, 0.0f));
            physics::box_collider slab = {};
            slab.halfExtents = math::vec3(50.0f, 0.5f, 50.0f);
            CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(floor, slab));
        }
        const ecs::entity box = fixture.create_at(math::vec3(0.0f, 0.5f, 0.0f));
        physics::rigid_body body = {};
        body.linearDamping = 0.0f;
        body.flags |= physics::rigid_body_flags::LOCK_ROTATION;
        CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(box, body));
        CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(box, physics::box_collider()));
        physics::physics_material rough = {};
        rough.friction = 1.0f;
        physics::physics_material slippery = {};
        slippery.friction = 0.0f;
        CONJURE_REQUIRE_OK(fixture.world.add<physics::physics_material>(floor, editBox ? rough : slippery));
        CONJURE_REQUIRE_OK(fixture.world.add<physics::physics_material>(box, editBox ? slippery : rough));
        fixture.run_steps(5);
        CONJURE_REQUIRE_OK(fixture.physics.set_linear_velocity(box, math::vec3(4.0f, 0.0f, 0.0f)));
        fixture.run_steps(30);
        const physics::rigid_body *sliding = fixture.world.get<physics::rigid_body>(box);
        REQUIRE(sliding != nullptr);
        REQUIRE(sliding->linearVelocity.x > 3.9f);

        physics::physics_material *surface = fixture.world.get<physics::physics_material>(editBox ? box : floor);
        REQUIRE(surface != nullptr);
        surface->friction = 1.0f;
        fixture.run_steps(120);
        const physics::rigid_body *stopped = fixture.world.get<physics::rigid_body>(box);
        REQUIRE(stopped != nullptr);
        CHECK(std::abs(stopped->linearVelocity.x) < 0.05f);
    }

    TEST_CASE("regression - code sweep F058 colliders without a rigid_body follow their local_transform") {
        // The change query asked for a rigid_body, so a body made of colliders alone stayed where it was
        // created whatever its transform said.
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = test_settings();
        settings.gravity = math::vec3(0.0f);
        physics_fixture fixture(jobs, settings);
        const ecs::entity wall = fixture.create_at(math::vec3(0.0f, 5.0f, 0.0f));
        CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(wall, physics::box_collider()));
        CONJURE_REQUIRE_OK(fixture.world.add<physics::sphere_collider>(wall, physics::sphere_collider()));
        fixture.run_step();
        REQUIRE(fixture.position_of(wall).x == doctest::Approx(0.0f));

        const math::quat turned = glm::angleAxis(math::radians(90.0f), math::vec3(0.0f, 1.0f, 0.0f));
        scene::local_transform *local = fixture.world.get<scene::local_transform>(wall);
        REQUIRE(local != nullptr);
        local->position = math::vec3(10.0f, 5.0f, 0.0f);
        local->rotation = turned;
        fixture.run_step();
        const std::optional<math::transform> pose = fixture.physics.body_pose(wall);
        REQUIRE(pose.has_value());
        CHECK(testing::approx_equal(pose->position, math::vec3(10.0f, 5.0f, 0.0f), 1.0e-5f));
        CHECK(testing::approx_equal(pose->rotation, turned, 1.0e-5f));
        std::array<ecs::entity, 2> out = {};
        CHECK(fixture.physics.overlap_sphere(math::vec3(0.0f, 5.0f, 0.0f), 0.05f, out) == 0);
        CHECK(fixture.physics.overlap_sphere(math::vec3(10.0f, 5.0f, 0.0f), 0.05f, out) == 1);

        // Its scale reaches the shape like the scale of a body with a rigid_body.
        local = fixture.world.get<scene::local_transform>(wall);
        REQUIRE(local != nullptr);
        local->scale = math::vec3(4.0f);
        fixture.run_steps(2);
        CHECK(fixture.physics.overlap_sphere(math::vec3(10.0f, 5.0f, 1.8f), 0.05f, out) == 1);
        CHECK(fixture.physics.body_count() == 1);
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("regression - code sweep F058 a collider edit and a velocity written in one frame both arrive") {
        // The rebuild of the shape runs before the rigid_body is compared: it must leave that comparison the
        // fields it did not apply itself, or the velocity written beside the collider is lost.
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = test_settings();
        settings.gravity = math::vec3(0.0f);
        physics_fixture fixture(jobs, settings);
        const ecs::entity box = fixture.spawn_box(math::vec3(0.0f, 5.0f, 0.0f));
        fixture.run_step();

        physics::box_collider *collider = fixture.world.get<physics::box_collider>(box);
        REQUIRE(collider != nullptr);
        collider->halfExtents = math::vec3(0.5f, 0.5f, 2.0f);
        physics::rigid_body *body = fixture.world.get<physics::rigid_body>(box);
        REQUIRE(body != nullptr);
        body->linearDamping = 0.0f;
        body->linearVelocity = math::vec3(2.0f, 0.0f, 0.0f);
        fixture.run_steps(30);
        CHECK(fixture.position_of(box).x == doctest::Approx(1.0f).epsilon(0.02));
        std::array<ecs::entity, 2> out = {};
        CHECK(fixture.physics.overlap_sphere(math::vec3(1.0f, 5.0f, 1.8f), 0.05f, out) == 1);
    }

    TEST_CASE("regression - code sweep F058 a physics_material added in the frame the motion type changes") {
        // The rebuild a new physics_material asks for applies the surface alone. It used to copy the whole
        // rigid_body into the row's mirror, so the motion type written in the same frame looked applied and
        // the body went on falling.
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        const ecs::entity box = fixture.spawn_box(math::vec3(0.0f, 50.0f, 0.0f));
        fixture.run_steps(10);
        const f32 before = fixture.position_of(box).y;
        REQUIRE(before < 50.0f);

        CONJURE_REQUIRE_OK(fixture.world.add<physics::physics_material>(box, physics::physics_material()));
        physics::rigid_body *body = fixture.world.get<physics::rigid_body>(box);
        REQUIRE(body != nullptr);
        body->motionType = physics::motion_type::STATIC;
        fixture.run_steps(10);
        CHECK(fixture.position_of(box).y == doctest::Approx(before).epsilon(1.0e-5));
    }

    TEST_CASE("regression - code sweep F417 parented, following and character rows are posed after rows are reused") {
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = test_settings();
        settings.gravity = math::vec3(0.0f);
        settings.allowSleeping = false;
        physics_fixture fixture(jobs, settings);
        const ecs::entity anchor = fixture.create_at(math::vec3(0.0f));
        const auto place_of = [](u32 index) {
            return math::vec3(static_cast<f32>(index % 10) * 4.0f, static_cast<f32>(index / 10) * 4.0f, 0.0f);
        };
        const auto adopt = [&](ecs::entity child) {
            scene::parent link = {};
            link.value = anchor;
            CONJURE_REQUIRE_OK(fixture.world.add<scene::parent>(child, link));
        };
        const auto follow_transform = [&](ecs::entity body, bool follows) {
            physics::rigid_body *authored = fixture.world.get<physics::rigid_body>(body);
            REQUIRE(authored != nullptr);
            authored->motionType = follows ? physics::motion_type::KINEMATIC : physics::motion_type::DYNAMIC;
            authored->flags = follows
              ? authored->flags | physics::rigid_body_flags::KINEMATIC_MOVES_WITH_TRANSFORM
              : authored->flags & ~physics::rigid_body_flags::KINEMATIC_MOVES_WITH_TRANSFORM;
        };
        const auto step_checked = [&](u32 steps) {
            for (u32 step = 0; step < steps; ++step) {
                fixture.run_step();
                CONJURE_REQUIRE_OK(fixture.physics.validate());
            }
        };
        const auto positions_of = [&](std::span<const ecs::entity> entities) {
            std::vector<math::vec3> positions = {};
            for (const ecs::entity entity : entities) {
                positions.push_back(fixture.position_of(entity));
            }
            return positions;
        };
        // Moves the anchor and every plate, walks every character, and checks that each of these rows was
        // re-posed while the loose bodies stayed where they were.
        const auto check_rows_follow = [&](
          std::span<const ecs::entity> children,
          std::span<const ecs::entity> plates,
          std::span<const ecs::entity> walkers,
          std::span<const ecs::entity> loose
        ) {
            const std::vector<math::vec3> childrenBefore = positions_of(children);
            const std::vector<math::vec3> platesBefore = positions_of(plates);
            const std::vector<math::vec3> walkersBefore = positions_of(walkers);
            const std::vector<math::vec3> looseBefore = positions_of(loose);
            const math::vec3 shift = math::vec3(0.0f, 0.0f, 3.0f);
            fixture.world.get<scene::local_transform>(anchor)->position += shift;
            for (const ecs::entity plate : plates) {
                fixture.world.get<scene::local_transform>(plate)->position += shift;
            }
            for (const ecs::entity walker : walkers) {
                fixture.world.get<physics::character_controller>(walker)->velocity = math::vec3(0.0f, 0.0f, 2.0f);
            }
            step_checked(1);
            for (usize index = 0; index < children.size(); ++index) {
                CAPTURE(index);
                const math::vec3 expected = childrenBefore[index] + shift;
                CHECK(testing::approx_equal(fixture.position_of(children[index]), expected, 1.0e-3f));
            }
            for (usize index = 0; index < plates.size(); ++index) {
                CAPTURE(index);
                const math::vec3 expected = platesBefore[index] + shift;
                CHECK(testing::approx_equal(fixture.position_of(plates[index]), expected, 1.0e-3f));
            }
            for (usize index = 0; index < loose.size(); ++index) {
                CAPTURE(index);
                CHECK(testing::approx_equal(fixture.position_of(loose[index]), looseBefore[index], 1.0e-4f));
            }
            step_checked(29);
            for (usize index = 0; index < walkers.size(); ++index) {
                CAPTURE(index);
                // Half a second at 2 m/s; the pull wrote the pose into the transform.
                CHECK(fixture.position_of(walkers[index]).z > walkersBefore[index].z + 0.5f);
                CHECK(testing::approx_equal(
                  fixture.transform_position(walkers[index]),
                  fixture.position_of(walkers[index]),
                  1.0e-4f
                ));
                fixture.world.get<physics::character_controller>(walkers[index])->velocity = math::vec3(0.0f);
            }
            // A child that drifts is written back into its transform by the pull's serial tail. It drifts back
            // again, so it never reaches its neighbour over the rounds of this case.
            if (!children.empty()) {
                const f32 localBefore = fixture.transform_position(children[0]).x;
                fixture.world.get<physics::rigid_body>(children[0])->linearVelocity = math::vec3(1.0f, 0.0f, 0.0f);
                step_checked(30);
                CHECK(fixture.transform_position(children[0]).x > localBefore + 0.25f);
                fixture.world.get<physics::rigid_body>(children[0])->linearVelocity = math::vec3(-1.0f, 0.0f, 0.0f);
                step_checked(30);
                CHECK(fixture.transform_position(children[0]).x == doctest::Approx(localBefore).epsilon(0.01));
                fixture.world.get<physics::rigid_body>(children[0])->linearVelocity = math::vec3(0.0f);
                step_checked(1);
            }
        };

        std::vector<ecs::entity> boxes = {};
        for (u32 index = 0; index < 50; ++index) {
            boxes.push_back(fixture.spawn_box(place_of(index)));
        }
        step_checked(2);
        std::vector<ecs::entity> children = {};
        std::vector<ecs::entity> plates = {};
        std::vector<ecs::entity> walkers = {};
        std::vector<ecs::entity> loose = {boxes[15], boxes[16], boxes[49]};
        // Every change below is the only one of its step, so each has to bring the rows its passes walk up to
        // date by itself.
        const auto check = [&] {
            step_checked(2);
            check_rows_follow(children, plates, walkers, loose);
        };
        const auto move_between = [](std::vector<ecs::entity> &from, std::vector<ecs::entity> &to, ecs::entity entity) {
            from.erase(std::find(from.begin(), from.end(), entity));
            to.push_back(entity);
        };

        // Live rows gain a parent, are made to follow their transform, and characters appear.
        for (u32 index = 0; index < 10; ++index) {
            adopt(boxes[index]);
            children.push_back(boxes[index]);
        }
        check();
        for (u32 index = 10; index < 15; ++index) {
            follow_transform(boxes[index], true);
            plates.push_back(boxes[index]);
        }
        check();
        walkers.push_back(fixture.spawn_character(math::vec3(0.0f, 40.0f, 0.0f)));
        walkers.push_back(fixture.spawn_character(math::vec3(4.0f, 40.0f, 0.0f)));
        check();

        // A row of each kind is destroyed.
        CONJURE_REQUIRE_OK(fixture.world.destroy_entity(boxes[0]));
        children.erase(children.begin());
        check();
        CONJURE_REQUIRE_OK(fixture.world.destroy_entity(boxes[10]));
        plates.erase(plates.begin());
        check();
        CONJURE_REQUIRE_OK(fixture.world.destroy_entity(walkers[0]));
        walkers.erase(walkers.begin());
        check();

        // A row loses its parent, another stops following its transform.
        CONJURE_REQUIRE_OK(fixture.world.remove<scene::parent>(boxes[1]));
        move_between(children, loose, boxes[1]);
        check();
        follow_transform(boxes[11], false);
        move_between(plates, loose, boxes[11]);
        check();

        // Plain rows go and come, so the freed indices are handed out again.
        for (u32 index = 20; index < 30; ++index) {
            CONJURE_REQUIRE_OK(fixture.world.destroy_entity(boxes[index]));
        }
        for (u32 index = 0; index < 6; ++index) {
            loose.push_back(fixture.spawn_box(place_of(60 + index)));
        }
        check();

        // Rows are created as a child, as a follower and as a character.
        for (u32 index = 0; index < 5; ++index) {
            children.push_back(fixture.spawn_box(place_of(70 + index)));
            adopt(children.back());
        }
        check();
        plates.push_back(fixture.spawn_following_plate(place_of(80)));
        plates.push_back(fixture.spawn_following_plate(place_of(81)));
        check();
        walkers.push_back(fixture.spawn_character(math::vec3(8.0f, 40.0f, 0.0f)));
        check();

        // And back: the loose ones are adopted and made to follow again.
        adopt(boxes[1]);
        move_between(loose, children, boxes[1]);
        check();
        follow_transform(boxes[11], true);
        move_between(loose, plates, boxes[11]);
        check();

        // A world that is detached and attached again finds every row again.
        fixture.physics.detach();
        CONJURE_REQUIRE_OK(fixture.physics.validate());
        CONJURE_REQUIRE_OK(fixture.physics.attach(fixture.world));
        step_checked(2);
        check_rows_follow(children, plates, walkers, loose);
    }

    TEST_CASE("regression - #349 a velocity written together with a change from STATIC reaches the body") {
        // The push compared the velocities while the row still said STATIC, which leaves them out, and then
        // took the whole component as applied: the body stood still under a component that said it moved.
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = test_settings();
        settings.gravity = math::vec3(0.0f);
        physics_fixture fixture(jobs, settings);
        const ecs::entity box = fixture.spawn_box(math::vec3(0.0f, 5.0f, 0.0f), physics::motion_type::STATIC);
        fixture.run_step();

        physics::motion_type next = physics::motion_type::DYNAMIC;
        SUBCASE("to DYNAMIC") {
        }
        SUBCASE("to KINEMATIC") {
            next = physics::motion_type::KINEMATIC;
        }
        physics::rigid_body *body = fixture.world.get<physics::rigid_body>(box);
        REQUIRE(body != nullptr);
        body->motionType = next;
        body->linearDamping = 0.0f;
        body->angularDamping = 0.0f;
        body->linearVelocity = math::vec3(2.0f, 0.0f, 0.0f);
        body->angularVelocity = math::vec3(0.0f, 1.0f, 0.0f);
        fixture.run_steps(60);
        CHECK(fixture.position_of(box).x == doctest::Approx(2.0f).epsilon(0.02));
        const physics::rigid_body *after = fixture.world.get<physics::rigid_body>(box);
        REQUIRE(after != nullptr);
        CHECK(after->linearVelocity.x == doctest::Approx(2.0f).epsilon(0.001));
        CHECK(after->angularVelocity.y == doctest::Approx(1.0f).epsilon(0.001));
    }

    TEST_CASE("regression - #349 a velocity written together with the lock or limit that held it reaches the body") {
        // The push set the velocities before the other properties, and Jolt cuts a velocity down to what the
        // body's locks and speed limit allow at that moment: the old ones. The body stood still, or crawled,
        // under a component that said it moved.
        enum class release : u8 {
            STATIC_WITH_LOCKS,   // turns DYNAMIC and loses its locks in the same write
            LOCKED_AXIS,         // a DYNAMIC body loses the lock on the axis it is sent along
            SPEED_LIMIT,         // a DYNAMIC body's maxLinearVelocity goes from 5 to 100 m/s
        };
        const physics::rigid_body_flags locks =
          physics::rigid_body_flags::LOCK_ROTATION | physics::rigid_body_flags::LOCK_TRANSLATION_X;
        core::jobs::job_system jobs = {};
        for (const release way : {release::STATIC_WITH_LOCKS, release::LOCKED_AXIS, release::SPEED_LIMIT}) {
            CAPTURE(static_cast<u32>(way));
            physics::physics_settings settings = test_settings();
            settings.gravity = math::vec3(0.0f);
            physics_fixture fixture(jobs, settings);
            const ecs::entity box = fixture.create_at(math::vec3(0.0f, 5.0f, 0.0f));
            physics::rigid_body authored = {};
            authored.linearDamping = 0.0f;
            authored.angularDamping = 0.0f;
            switch (way) {
                case release::STATIC_WITH_LOCKS:
                    authored.motionType = physics::motion_type::STATIC;
                    authored.flags |= locks;
                    break;
                case release::LOCKED_AXIS:
                    authored.flags |= locks;
                    break;
                case release::SPEED_LIMIT:
                    authored.maxLinearVelocity = 5.0f;
                    break;
            }
            CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(box, authored));
            CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(box, physics::box_collider()));
            fixture.run_step();

            physics::rigid_body *body = fixture.world.get<physics::rigid_body>(box);
            REQUIRE(body != nullptr);
            const f32 speed = way == release::SPEED_LIMIT ? 50.0f : 2.0f;
            body->motionType = physics::motion_type::DYNAMIC;
            body->flags = body->flags & ~locks;
            body->maxLinearVelocity = 100.0f;
            body->linearVelocity = math::vec3(speed, 0.0f, 0.0f);
            body->angularVelocity = math::vec3(0.0f, 1.0f, 0.0f);
            fixture.run_steps(60);
            CHECK(fixture.position_of(box).x == doctest::Approx(speed).epsilon(0.02));
            const physics::rigid_body *after = fixture.world.get<physics::rigid_body>(box);
            REQUIRE(after != nullptr);
            CHECK(after->linearVelocity.x == doctest::Approx(speed).epsilon(0.001));
            CHECK(after->angularVelocity.y == doctest::Approx(1.0f).epsilon(0.001));
        }
    }

    TEST_CASE("regression - #349 a rigid_body edit made between the step and the pull reaches the body") {
        // The pull took the whole component for the row's mirror, so a field written after the push looked
        // applied at the next push and never reached Jolt. A system that runs in PHYSICS_STEP after the step,
        // or before the pull in FIXED_END, writes in that window.
        enum class late_edit : u8 {
            MOTION_TYPE,
            GRAVITY_FACTOR,
            LAYER,
        };
        core::jobs::job_system jobs = {};
        for (const bool parented : {false, true}) {
            for (const late_edit edit : {late_edit::MOTION_TYPE, late_edit::GRAVITY_FACTOR, late_edit::LAYER}) {
                CAPTURE(parented);
                CAPTURE(static_cast<u32>(edit));
                physics::physics_settings settings = test_settings();
                settings.allowSleeping = false;
                REQUIRE(settings.layers.add_layer(core::string_id("apart")).has_value());
                settings.layers.set_collides(0, 1, false);
                physics_fixture fixture(jobs, settings);
                (void)fixture.spawn_ground();
                // The LAYER box rests on the ground, which its new layer does not collide with; the others fall.
                const f32 startHeight = edit == late_edit::LAYER ? 0.5f : 50.0f;
                const ecs::entity box = fixture.spawn_box(math::vec3(0.0f, startHeight, 0.0f));
                if (parented) {
                    // The pull writes a parented body row by row (pull_parented_rows), not chunk by chunk.
                    const ecs::entity parent = fixture.create_at(math::vec3(0.0f));
                    scene::parent link = {};
                    link.value = parent;
                    CONJURE_REQUIRE_OK(fixture.world.add<scene::parent>(box, link));
                }
                fixture.run_steps(10);

                fixture.physics.push_transforms(STEP);
                fixture.physics.step(STEP);
                physics::rigid_body *body = fixture.world.get<physics::rigid_body>(box);
                REQUIRE(body != nullptr);
                switch (edit) {
                    case late_edit::MOTION_TYPE: body->motionType = physics::motion_type::STATIC; break;
                    case late_edit::GRAVITY_FACTOR: body->gravityFactor = 0.0f; break;
                    case late_edit::LAYER: body->layer = 1; break;
                }
                fixture.physics.pull_transforms();
                fixture.physics.collect_contact_events();

                // The next push sees the edit.
                fixture.run_step();
                const math::vec3 position = fixture.position_of(box);
                const physics::rigid_body *now = fixture.world.get<physics::rigid_body>(box);
                REQUIRE(now != nullptr);
                const f32 fallSpeed = now->linearVelocity.y;
                fixture.run_steps(30);
                switch (edit) {
                    case late_edit::MOTION_TYPE:
                        CHECK(fixture.position_of(box).y == doctest::Approx(position.y).epsilon(1.0e-5));
                        break;
                    case late_edit::GRAVITY_FACTOR: {
                        // Without gravity only the damping changes the speed, and it makes it smaller.
                        const physics::rigid_body *later = fixture.world.get<physics::rigid_body>(box);
                        REQUIRE(later != nullptr);
                        REQUIRE(fallSpeed < -1.0f);
                        CHECK(later->linearVelocity.y >= fallSpeed);
                        break;
                    }
                    case late_edit::LAYER:
                        // Through the ground it no longer collides with.
                        CHECK(fixture.position_of(box).y < -0.5f);
                        break;
                }
            }
        }
    }

    TEST_CASE("regression - #358 a frozen body that is released with the velocity it had moves again") {
        // A body that became STATIC lost its velocity, and its component went on showing it. The push finds a
        // written velocity by comparing it with what the component showed, so the old velocity written back
        // looked like no write: the body stood still.
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = test_settings();
        settings.gravity = math::vec3(0.0f);
        physics_fixture fixture(jobs, settings);
        const ecs::entity box = fixture.spawn_box(math::vec3(0.0f, 5.0f, 0.0f));
        physics::rigid_body *body = fixture.world.get<physics::rigid_body>(box);
        REQUIRE(body != nullptr);
        body->linearDamping = 0.0f;
        body->angularDamping = 0.0f;
        body->linearVelocity = math::vec3(2.0f, 0.0f, 0.0f);
        body->angularVelocity = math::vec3(0.0f, 1.0f, 0.0f);
        fixture.run_steps(10);
        body = fixture.world.get<physics::rigid_body>(box);
        REQUIRE(body != nullptr);
        const physics::rigid_body moving = *body;
        REQUIRE(moving.linearVelocity.x == doctest::Approx(2.0f).epsilon(0.001));
        REQUIRE(moving.angularVelocity.y == doctest::Approx(1.0f).epsilon(0.001));

        body->motionType = physics::motion_type::STATIC;
        fixture.run_step();
        const math::vec3 frozenAt = fixture.position_of(box);
        fixture.run_steps(5);
        body = fixture.world.get<physics::rigid_body>(box);
        REQUIRE(body != nullptr);
        // What the body has while it is STATIC: none.
        CHECK(body->linearVelocity == math::vec3(0.0f));
        CHECK(body->angularVelocity == math::vec3(0.0f));
        REQUIRE(fixture.position_of(box) == frozenAt);

        bool moves = true;
        SUBCASE("with DYNAMIC and the two velocities") {
            body->motionType = physics::motion_type::DYNAMIC;
            body->linearVelocity = moving.linearVelocity;
            body->angularVelocity = moving.angularVelocity;
        }
        SUBCASE("with a copy of the component saved while it moved") {
            *body = moving;
        }
        SUBCASE("with DYNAMIC alone it starts at rest") {
            body->motionType = physics::motion_type::DYNAMIC;
            moves = false;
        }
        const u32 steps = 30;
        fixture.run_steps(steps);
        const physics::rigid_body *after = fixture.world.get<physics::rigid_body>(box);
        REQUIRE(after != nullptr);
        if (moves) {
            CHECK(after->linearVelocity.x == doctest::Approx(2.0f).epsilon(0.001));
            CHECK(after->angularVelocity.y == doctest::Approx(1.0f).epsilon(0.001));
            const f32 travelled = fixture.position_of(box).x - frozenAt.x;
            CHECK(travelled == doctest::Approx(2.0f * static_cast<f32>(steps) * STEP).epsilon(0.02));
        } else {
            CHECK(after->linearVelocity == math::vec3(0.0f));
            CHECK(after->angularVelocity == math::vec3(0.0f));
            CHECK(fixture.position_of(box) == frozenAt);
        }
    }

    TEST_CASE("regression - #358 a body carried by its transform shows the velocity it is carried with") {
        // The pull never wrote the velocities of a KINEMATIC body that follows its transform: its component
        // said zero while the body held the velocity of its last move. Let go with a velocity of zero, which
        // the push took for no write, it went on at the speed it was carried with.
        enum class let_go : u8 {
            STOPPED,     // made DYNAMIC with both velocities written as zero
            THROWN,      // made DYNAMIC and nothing else: it keeps the velocity the component shows
            UNHOOKED,    // stays KINEMATIC without the flag, with both velocities written as zero
        };
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = test_settings();
        settings.gravity = math::vec3(0.0f);
        const f32 speed = 3.0f;   // metres a second along x
        const f32 turn = 1.5f;    // radians a second about y
        const math::vec3 up = math::vec3(0.0f, 1.0f, 0.0f);
        for (const bool parented : {false, true}) {
            for (const let_go way : {let_go::STOPPED, let_go::THROWN, let_go::UNHOOKED}) {
                CAPTURE(parented);
                CAPTURE(static_cast<u32>(way));
                physics_fixture fixture(jobs, settings);
                const ecs::entity crate = fixture.create_at(math::vec3(0.0f, 5.0f, 0.0f));
                if (parented) {
                    // The pull writes a parented body row by row (pull_parented_rows), not chunk by chunk.
                    const ecs::entity parent = fixture.create_at(math::vec3(0.0f));
                    scene::parent link = {};
                    link.value = parent;
                    CONJURE_REQUIRE_OK(fixture.world.add<scene::parent>(crate, link));
                }
                physics::rigid_body carried = {};
                carried.motionType = physics::motion_type::KINEMATIC;
                carried.flags = physics::rigid_body_flags::KINEMATIC_MOVES_WITH_TRANSFORM;
                carried.linearDamping = 0.0f;
                carried.angularDamping = 0.0f;
                CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(crate, carried));
                CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(crate));
                fixture.run_step();
                for (u32 step = 0; step < 10; ++step) {
                    scene::local_transform *local = fixture.world.get<scene::local_transform>(crate);
                    REQUIRE(local != nullptr);
                    local->position.x += speed * STEP;
                    local->rotation = glm::angleAxis(turn * STEP * static_cast<f32>(step + 1), up);
                    fixture.run_step();
                }
                physics::rigid_body *body = fixture.world.get<physics::rigid_body>(crate);
                REQUIRE(body != nullptr);
                // The turn is read back from the small angle between two poses, which costs it some digits.
                CHECK(body->linearVelocity.x == doctest::Approx(speed).epsilon(0.001));
                CHECK(body->angularVelocity.y == doctest::Approx(turn).epsilon(0.01));

                const std::optional<math::transform> letGoAt = fixture.physics.body_pose(crate);
                REQUIRE(letGoAt.has_value());
                if (way == let_go::UNHOOKED) {
                    body->flags = physics::rigid_body_flags::NONE;
                } else {
                    body->motionType = physics::motion_type::DYNAMIC;
                }
                if (way != let_go::THROWN) {
                    body->linearVelocity = math::vec3(0.0f);
                    body->angularVelocity = math::vec3(0.0f);
                }
                const u32 steps = 30;
                fixture.run_steps(steps);
                const std::optional<math::transform> later = fixture.physics.body_pose(crate);
                REQUIRE(later.has_value());
                const physics::rigid_body *after = fixture.world.get<physics::rigid_body>(crate);
                REQUIRE(after != nullptr);
                if (way == let_go::THROWN) {
                    CHECK(after->linearVelocity.x == doctest::Approx(speed).epsilon(0.001));
                    CHECK(after->angularVelocity.y == doctest::Approx(turn).epsilon(0.01));
                    const f32 travelled = later->position.x - letGoAt->position.x;
                    CHECK(travelled == doctest::Approx(speed * static_cast<f32>(steps) * STEP).epsilon(0.02));
                } else {
                    CHECK(after->linearVelocity == math::vec3(0.0f));
                    CHECK(after->angularVelocity == math::vec3(0.0f));
                    CHECK(testing::approx_equal(later->position, letGoAt->position, 1.0e-4f));
                    CHECK(testing::approx_equal(later->rotation, letGoAt->rotation, 1.0e-4f));
                }
            }
        }
    }

    TEST_CASE("regression - #358 a carried body shows what a command made of its velocity and is let go with it") {
        // teleport() and the two velocity setters change a body and its row's mirror together. The pull compared
        // the body with the mirror, found them equal and left the component at the velocity of the last move.
        // Made DYNAMIC one step later with nothing else written, the body was given that old velocity again.
        enum class command : u8 {
            TELEPORT,      // physics_world::teleport: the body stands still at the target
            VELOCITIES,    // set_linear_velocity and set_angular_velocity
        };
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = test_settings();
        settings.gravity = math::vec3(0.0f);
        const f32 speed = 3.0f;   // metres a second along x
        const f32 turn = 1.5f;    // radians a second about y
        const math::vec3 up = math::vec3(0.0f, 1.0f, 0.0f);
        const math::vec3 setLinear = math::vec3(0.0f, 0.0f, 2.0f);
        const math::vec3 setAngular = math::vec3(0.0f);
        math::transform slot = {};
        slot.position = math::vec3(-4.0f, 5.0f, 2.0f);
        for (const bool parented : {false, true}) {
            for (const command given : {command::TELEPORT, command::VELOCITIES}) {
                CAPTURE(parented);
                CAPTURE(static_cast<u32>(given));
                physics_fixture fixture(jobs, settings);
                const ecs::entity crate = fixture.create_at(math::vec3(0.0f, 5.0f, 0.0f));
                if (parented) {
                    // The pull writes a parented body row by row (pull_parented_rows), not chunk by chunk.
                    const ecs::entity parent = fixture.create_at(math::vec3(0.0f));
                    scene::parent link = {};
                    link.value = parent;
                    CONJURE_REQUIRE_OK(fixture.world.add<scene::parent>(crate, link));
                }
                physics::rigid_body carried = {};
                carried.motionType = physics::motion_type::KINEMATIC;
                carried.flags = physics::rigid_body_flags::KINEMATIC_MOVES_WITH_TRANSFORM;
                carried.linearDamping = 0.0f;
                carried.angularDamping = 0.0f;
                CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(crate, carried));
                CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(crate));
                fixture.run_step();
                for (u32 step = 0; step < 10; ++step) {
                    scene::local_transform *local = fixture.world.get<scene::local_transform>(crate);
                    REQUIRE(local != nullptr);
                    local->position.x += speed * STEP;
                    local->rotation = glm::angleAxis(turn * STEP * static_cast<f32>(step + 1), up);
                    fixture.run_step();
                }
                physics::rigid_body *body = fixture.world.get<physics::rigid_body>(crate);
                REQUIRE(body != nullptr);
                REQUIRE(body->linearVelocity.x == doctest::Approx(speed).epsilon(0.001));
                REQUIRE(body->angularVelocity.y == doctest::Approx(turn).epsilon(0.01));

                // The command, in a step in which the transform is not moved.
                if (given == command::TELEPORT) {
                    CONJURE_REQUIRE_OK(fixture.physics.teleport(crate, slot));
                } else {
                    CONJURE_REQUIRE_OK(fixture.physics.set_linear_velocity(crate, setLinear));
                    CONJURE_REQUIRE_OK(fixture.physics.set_angular_velocity(crate, setAngular));
                }
                fixture.run_step();
                body = fixture.world.get<physics::rigid_body>(crate);
                REQUIRE(body != nullptr);
                const math::vec3 shownLinear = given == command::TELEPORT ? math::vec3(0.0f) : setLinear;
                CHECK(body->linearVelocity == shownLinear);
                CHECK(body->angularVelocity == setAngular);   // zero after either command

                // Let go one step later with nothing but the motion type: the body keeps what the component shows.
                const std::optional<math::transform> letGoAt = fixture.physics.body_pose(crate);
                REQUIRE(letGoAt.has_value());
                if (given == command::TELEPORT) {
                    CHECK(testing::approx_equal(letGoAt->position, slot.position, 1.0e-4f));
                }
                body->motionType = physics::motion_type::DYNAMIC;
                const u32 steps = 30;
                fixture.run_steps(steps);
                const std::optional<math::transform> later = fixture.physics.body_pose(crate);
                REQUIRE(later.has_value());
                const physics::rigid_body *after = fixture.world.get<physics::rigid_body>(crate);
                REQUIRE(after != nullptr);
                CHECK(testing::approx_equal(after->linearVelocity, shownLinear, 1.0e-4f));
                CHECK(testing::approx_equal(after->angularVelocity, setAngular, 1.0e-4f));
                const math::vec3 expected = letGoAt->position + shownLinear * (static_cast<f32>(steps) * STEP);
                CHECK(testing::approx_equal(later->position, expected, 1.0e-3f));
                CHECK(testing::approx_equal(later->rotation, letGoAt->rotation, 1.0e-4f));
            }
        }
    }

    TEST_CASE("regression - #358 a STATIC body shows no velocity and takes none") {
        // A STATIC rigid_body kept whatever velocity its component was authored with or was written, and Jolt
        // kept the authored one for the day the body was made to move.
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = test_settings();
        settings.gravity = math::vec3(0.0f);
        physics_fixture fixture(jobs, settings);
        const math::vec3 linear = math::vec3(2.0f, 0.0f, 0.0f);
        const math::vec3 angular = math::vec3(0.0f, 1.0f, 0.0f);
        const math::vec3 start = math::vec3(0.0f, 5.0f, 0.0f);
        const ecs::entity box = fixture.create_at(start);
        physics::rigid_body authored = {};
        authored.motionType = physics::motion_type::STATIC;
        authored.linearDamping = 0.0f;
        authored.angularDamping = 0.0f;
        SUBCASE("authored with one") {
            authored.linearVelocity = linear;
            authored.angularVelocity = angular;
            CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(box, authored));
            CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(box));
            fixture.run_step();
        }
        SUBCASE("written one while it is STATIC") {
            CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(box, authored));
            CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(box));
            fixture.run_step();
            physics::rigid_body *written = fixture.world.get<physics::rigid_body>(box);
            REQUIRE(written != nullptr);
            written->linearVelocity = linear;
            written->angularVelocity = angular;
            fixture.run_step();
        }
        physics::rigid_body *body = fixture.world.get<physics::rigid_body>(box);
        REQUIRE(body != nullptr);
        CHECK(body->linearVelocity == math::vec3(0.0f));
        CHECK(body->angularVelocity == math::vec3(0.0f));

        // Made to move with nothing else written, it has no velocity to start with.
        body->motionType = physics::motion_type::DYNAMIC;
        fixture.run_steps(30);
        const physics::rigid_body *after = fixture.world.get<physics::rigid_body>(box);
        REQUIRE(after != nullptr);
        CHECK(after->linearVelocity == math::vec3(0.0f));
        CHECK(after->angularVelocity == math::vec3(0.0f));
        CHECK(fixture.position_of(box) == start);
    }
}
