#include "conjure/testing/doctest.h"
#include "conjure/testing/log_capture.h"
#include "physics_test_fixture.h"

#include "conjure/assets/asset_ref.h"
#include "conjure/physics/collision_mesh_asset.h"
#include "conjure/core/math/ray.h"
#include "conjure/core/math/transform.h"
#include "conjure/core/string_id.h"
#include "conjure/physics/character_controller.h"
#include "conjure/physics/components.h"
#include "conjure/physics/queries.h"
#include "conjure/scene/components.h"

#include <array>
#include <cmath>
#include <limits>
#include <optional>

using namespace conjure;
using namespace physics_test;

namespace {
    [[nodiscard]] physics::physics_settings still_world() {
        physics::physics_settings settings = test_settings();
        settings.gravity = math::vec3(0.0f);
        return settings;
    }

    [[nodiscard]] ecs::entity add_part(physics_fixture &f, ecs::entity parent, f32 x, bool trigger = false) {
        const auto part = f.create_at(math::vec3(x, 0.0f, 0.0f));
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(part, scene::parent{parent}));
        physics::box_collider box = {};
        box.isTrigger = trigger;
        CONJURE_REQUIRE_OK(f.world.add<physics::box_collider>(part, box));
        return part;
    }

    [[nodiscard]] std::optional<physics::raycast_hit> above(physics_fixture &f, f32 x, bool sensors = false) {
        const math::ray ray = {math::vec3(x, 10.0f, 0.0f), math::vec3(0.0f, -1.0f, 0.0f)};
        physics::query_filter filter = {};
        filter.includeTriggers = sensors;
        return f.physics.raycast(ray, 20.0f, filter);
    }

    [[nodiscard]] ecs::entity owner_at(physics_fixture &f, f32 x) {
        const auto hit = above(f, x);
        return hit ? hit->entity : ecs::NULL_ENTITY;
    }
}

TEST_SUITE("physics/child_colliders") {
    TEST_CASE("ignore_collision - an empty folder includes separate child bodies and sensors") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto folder = f.create_at(math::vec3(0.0f));
        const auto floor = f.spawn_ground();
        const auto sensor = f.spawn_static_trigger(math::vec3(0.0f, -2.0f, 0.0f), math::vec3(2.0f));
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(floor, scene::parent{folder}));
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(sensor, scene::parent{folder}));
        const auto actor = f.spawn_box(math::vec3(0.0f, 0.5f, 0.0f));
        const auto other = f.spawn_box(math::vec3(4.0f, 0.5f, 0.0f));
        f.run_steps(5);
        REQUIRE(f.physics.ignore_collision(actor, folder));
        for (u32 i = 0; i < 60; ++i) {
            f.run_step();
            CHECK(f.physics.trigger_stays().empty());
        }
        CHECK(f.position_of(actor).y < -2.0f);
        CHECK(std::abs(f.position_of(other).y - 0.5f) < 0.02f);
        REQUIRE(f.physics.ignore_collision(folder, actor, false));
        math::transform above = {};
        above.position.y = 1.0f;
        CONJURE_REQUIRE_OK(f.physics.teleport(actor, above));
        f.run_steps(60);
        CHECK(std::abs(f.position_of(actor).y - 0.5f) < 0.02f);
    }

    TEST_CASE("regression - #482 a zero group rotation drops only that part until repaired") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs, still_world());
        const auto owner = f.spawn_box(math::vec3(0.0f));
        const auto group = f.create_at(math::vec3(0.0f));
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(group, scene::parent{owner}));
        (void) add_part(f, group, 2.0f);
        f.run_step();
        REQUIRE(owner_at(f, 2.0f) == owner);
        testing::log_capture logs = {};
        auto &local = CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::local_transform>(group));
        local.rotation = math::quat(0.0f, 0.0f, 0.0f, 0.0f);
        f.run_steps(5);
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(owner_at(f, 0.0f) == owner);
        CHECK_FALSE(above(f, 2.0f));
        CONJURE_REQUIRE_OK(f.world.set<scene::local_transform>(group, at(math::vec3(0.0f))));
        f.run_step();
        CHECK(owner_at(f, 2.0f) == owner);
    }

    TEST_CASE("regression - #482 rounded group and part rotations keep the assembly rigid") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs, still_world());
        const auto owner = f.create_at(math::vec3(0.0f));
        CONJURE_REQUIRE_OK(f.world.add<physics::rigid_body>(owner));
        const auto group = f.create_at(math::vec3(0.0f));
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(group, scene::parent{owner}));
        const auto part = add_part(f, group, 2.0f);
        const math::quat typed(0.707f, 0.0f, 0.0f, 0.707f);
        for (const auto entity : {owner, group, part}) {
            CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::local_transform>(entity)).rotation = typed;
        }
        auto &leaf = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(part));
        leaf.rotation = typed;
        leaf.halfExtents = math::vec3(1.0f, 0.25f, 0.25f);
        f.run_steps(120);
        REQUIRE(f.settled(owner));
        const auto hit = above(f, -2.8f);
        REQUIRE(hit.has_value());
        CHECK(hit->entity == owner);
        CHECK(hit->part == part);
        CHECK(std::abs(hit->distance - 9.75f) < 1.0e-4f);
        for (const auto entity : {owner, group, part}) {
            CHECK(CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::local_transform>(entity)).rotation == typed);
        }
        f.run_step();
        CHECK(f.settled(owner));
    }

    TEST_CASE("child colliders - four legs give a parked body its first shape and leave no fixed copies") {
        for_each_job_mode([](core::jobs::job_system &jobs) {
            physics_fixture f(jobs, still_world());
            const auto table = f.create_at(math::vec3(1.0f, 0.0f, 0.0f));
            CONJURE_REQUIRE_OK(f.world.add<physics::rigid_body>(table));
            f.run_step();
            REQUIRE_FALSE(f.physics.has_body(table));
            std::array<ecs::entity, 4> legs = {};
            for (u32 i = 0; i < legs.size(); ++i) {
                legs[i] = add_part(f, table, static_cast<f32>(i) * 2.0f);
            }
            f.run_step();
            CHECK(f.physics.body_count() == 1);
            CHECK(f.physics.has_body(table));
            for (const auto leg : legs) {
                CHECK_FALSE(f.physics.has_body(leg));
            }
            math::transform pose = {};
            pose.position.x = 12.0f;
            CONJURE_REQUIRE_OK(f.physics.teleport(table, pose));
            f.run_step();
            CHECK_FALSE(above(f, 1.0f));
            for (u32 i = 0; i < legs.size(); ++i) {
                CHECK(owner_at(f, 12.0f + static_cast<f32>(i) * 2.0f) == table);
            }
            for (const auto leg : legs) {
                CONJURE_REQUIRE_OK(f.world.destroy_entity(leg));
            }
            f.run_step();
            CHECK(f.physics.body_count() == 0);
            CONJURE_CHECK_OK(f.physics.validate());
        });
    }

    TEST_CASE("child colliders - a moved grouping node transfers parts and switches choose the nearest active body") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs, still_world());
        const auto a = f.spawn_box(math::vec3(1.0f, 0.0f, 0.0f), physics::motion_type::KINEMATIC);
        const auto b = f.spawn_box(math::vec3(10.0f, 0.0f, 0.0f), physics::motion_type::STATIC);
        const auto group = f.create_at(math::vec3(1.0f, 0.0f, 0.0f));
        const auto part = add_part(f, group, 2.0f);
        f.run_step();
        CHECK(owner_at(f, 3.0f) == part);
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(group, scene::parent{a}));
        f.run_step();
        CHECK(owner_at(f, 4.0f) == a);
        f.world.get<scene::parent>(group)->value = b;
        f.world.get<scene::local_transform>(group)->position.x = 2.0f;
        f.run_step();
        CHECK_FALSE(above(f, 4.0f));
        CHECK(owner_at(f, 14.0f) == b);
        CONJURE_REQUIRE_OK(f.world.add<physics::rigid_body>(group));
        f.run_step();
        CHECK(owner_at(f, 14.0f) == group);
        const auto bodyId = f.registry.id_of<physics::rigid_body>();
        CONJURE_REQUIRE_OK(f.world.set_component_enabled(group, bodyId, false));
        f.run_step();
        CHECK(owner_at(f, 14.0f) == b);
        CONJURE_REQUIRE_OK(f.world.set_component_enabled(group, bodyId, true));
        f.run_step();
        CHECK(owner_at(f, 14.0f) == group);
        CONJURE_REQUIRE_OK(f.world.remove<scene::parent>(part));
        f.run_step();
        CHECK(owner_at(f, 2.0f) == part);
        CHECK_FALSE(f.physics.has_body(group));
        CONJURE_CHECK_OK(f.physics.validate());
    }

    TEST_CASE("child colliders - a disabled part already present at attach joins when enabled") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs, still_world());
        f.physics.detach();
        const auto owner = f.spawn_box(math::vec3(0.0f));
        const auto part = add_part(f, owner, 3.0f);
        CONJURE_REQUIRE_OK(f.world.add<scene::disabled>(part));
        CONJURE_REQUIRE_OK(f.physics.attach(f.world));
        f.run_step();
        CHECK_FALSE(above(f, 3.0f));
        CONJURE_REQUIRE_OK(f.world.remove<scene::disabled>(part));
        f.run_step();
        CHECK(f.physics.body_count() == 1);
        CHECK(owner_at(f, 3.0f) == owner);
    }

    TEST_CASE("child colliders - unchanged folders resume ownership on a path edit or switch") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs, still_world());
        const auto root = f.create_at(math::vec3(0.0f));
        const auto group = f.create_at(math::vec3(0.0f));
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(group, scene::parent{root}));
        const auto a = add_part(f, group, 3.0f);
        const auto b = add_part(f, group, 6.0f);
        const auto other = f.spawn_box(math::vec3(0.0f), physics::motion_type::STATIC);
        f.run_steps(4);
        CHECK(owner_at(f, 3.0f) == a);
        CHECK(owner_at(f, 6.0f) == b);
        f.world.get<scene::parent>(group)->value = other;
        f.run_step();
        CHECK(owner_at(f, 3.0f) == other);
        CHECK(owner_at(f, 6.0f) == other);
        f.world.get<scene::parent>(group)->value = root;
        f.run_steps(2);
        CONJURE_REQUIRE_OK(f.world.add<physics::rigid_body>(root));
        f.run_step();
        CHECK(owner_at(f, 3.0f) == root);
        const auto id = f.registry.id_of<physics::rigid_body>();
        CONJURE_REQUIRE_OK(f.world.set_component_enabled(root, id, false));
        f.run_steps(2);
        CHECK(owner_at(f, 6.0f) == b);
        CONJURE_REQUIRE_OK(f.world.set_component_enabled(root, id, true));
        f.run_step();
        CHECK(owner_at(f, 6.0f) == root);
    }

    TEST_CASE("child colliders - destroying an owner leaves surviving children as static bodies") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs, still_world());
        const auto owner = f.spawn_box(math::vec3(0.0f));
        const auto a = add_part(f, owner, 2.0f);
        const auto b = add_part(f, owner, 5.0f);
        f.run_step();
        REQUIRE(f.physics.body_count() == 1);
        CONJURE_REQUIRE_OK(f.world.destroy_entity(owner));
        f.run_step();
        CHECK(f.physics.body_count() == 2);
        CHECK(owner_at(f, 2.0f) == a);
        CHECK(owner_at(f, 5.0f) == b);
        CONJURE_CHECK_OK(f.physics.validate());
    }

    TEST_CASE("child colliders - a solid rail reports contact on the owner in both job modes") {
        const auto slide = [](core::jobs::job_system &jobs) {
            physics_fixture f(jobs);
            const auto owner = f.spawn_box(math::vec3(0.0f), physics::motion_type::STATIC);
            const auto rail = add_part(f, owner, 4.0f);
            f.world.get<physics::box_collider>(rail)->halfExtents.x = 2.0f;
            const auto load = f.spawn_box(math::vec3(4.0f, 0.998f, 0.0f));
            f.run_step();
            const auto events = f.physics.contact_events();
            REQUIRE(events.size() == 1);
            CHECK(events[0].kind == physics::contact_kind::ENTER);
            CHECK(((events[0].a == owner && events[0].b == load) || (events[0].a == load && events[0].b == owner)));
            CONJURE_REQUIRE_OK(f.physics.add_impulse(load, math::vec3(1.0f, 0.0f, 0.0f)));
            f.run_steps(30);
            CHECK(f.position_of(load).y > 0.95f);
            return *f.world.get<scene::local_transform>(load);
        };
        core::jobs::job_system inlineJobs = {};
        const auto serial = slide(inlineJobs);
        core::jobs::job_system workers = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = parallel_worker_count();
        REQUIRE(workers.start(desc).has_value());
        const auto parallel = slide(workers);
        workers.stop();
        CHECK(parallel == serial);
    }

    TEST_CASE("child colliders - the owner's friction wins and a conflicting surface warns once") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto owner = f.spawn_box(math::vec3(0.0f), physics::motion_type::STATIC);
        const auto rail = add_part(f, owner, 4.0f);
        f.world.get<physics::box_collider>(rail)->halfExtents.x = 2.0f;
        physics::physics_material ice = {};
        ice.friction = 0.0f;
        CONJURE_REQUIRE_OK(f.world.add<physics::physics_material>(owner, ice));
        physics::physics_material rough = {};
        rough.friction = 1.0f;
        CONJURE_REQUIRE_OK(f.world.add<physics::physics_material>(rail, rough));
        const auto load = f.spawn_box(math::vec3(4.0f, 0.998f, 0.0f));
        auto &body = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(load));
        body.linearDamping = 0.0f;
        body.linearVelocity.x = 1.0f;
        testing::log_capture logs = {};
        f.run_steps(30);
        CHECK(f.position_of(load).y > 0.95f);
        CHECK(f.world.get<physics::rigid_body>(load)->linearVelocity.x == doctest::Approx(1.0f).epsilon(0.001));
        CHECK(logs.contains("uses the physics material"));
        CHECK(logs.count(core::log_level::WARN) == 1);
        // Another edit that still disagrees says nothing new. One that agrees arms the warning again.
        f.world.get<physics::physics_material>(rail)->friction = 0.5f;
        f.run_step();
        CHECK(logs.count(core::log_level::WARN) == 1);
        f.world.get<physics::physics_material>(rail)->friction = 0.0f;
        f.run_step();
        CHECK(logs.count(core::log_level::WARN) == 1);
        f.world.get<physics::physics_material>(rail)->friction = 1.0f;
        f.run_step();
        CHECK(logs.count(core::log_level::WARN) == 2);
    }

    TEST_CASE("child colliders - two offset cubes set the mass centre and inertia about it") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs, still_world());
        const auto owner = f.create_at(math::vec3(0.0f));
        const physics::rigid_body body = {.mass = 6.0f, .linearDamping = 0.0f, .angularDamping = 0.0f};
        CONJURE_REQUIRE_OK(f.world.add<physics::rigid_body>(owner, body));
        (void)add_part(f, owner, 1.0f);
        (void)add_part(f, owner, 3.0f);
        f.run_step();
        const math::vec3 impulse(0.0f, 6.0f, 0.0f);
        f32 expectedSpin = 0.0f;
        SUBCASE("through the combined centre") {
            CONJURE_REQUIRE_OK(f.physics.add_impulse_at(owner, impulse, math::vec3(2.0f, 0.0f, 0.0f)));
        }
        SUBCASE("through the right cube") {
            // Two 3 kg unit cubes, each a metre from the centre. Iz = 2 * (3/6 + 3) = 7.
            CONJURE_REQUIRE_OK(f.physics.add_impulse_at(owner, impulse, math::vec3(3.0f, 0.0f, 0.0f)));
            expectedSpin = 6.0f / 7.0f;
        }
        f.run_step();
        const auto &pulled = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(owner));
        CHECK(pulled.linearVelocity.y == doctest::Approx(1.0f));
        CHECK(pulled.angularVelocity.z == doctest::Approx(expectedSpin).epsilon(0.001));
    }

    TEST_CASE("child colliders - adding and removing a part wakes the sleeping owner") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs, still_world());
        const auto owner = f.spawn_box(math::vec3(0.0f));
        f.run_step();
        CONJURE_REQUIRE_OK(f.physics.sleep(owner));
        f.run_step();
        REQUIRE(f.settled(owner));
        const auto rail = add_part(f, owner, 3.0f);
        f.run_step();
        CHECK_FALSE(f.physics.is_sleeping(owner));
        CHECK(owner_at(f, 3.0f) == owner);
        CONJURE_REQUIRE_OK(f.physics.sleep(owner));
        f.run_step();
        REQUIRE(f.settled(owner));
        CONJURE_REQUIRE_OK(f.world.remove<physics::box_collider>(rail));
        f.run_step();
        CHECK_FALSE(f.physics.is_sleeping(owner));
        CHECK_FALSE(above(f, 3.0f));
        CHECK(owner_at(f, 0.0f) == owner);
    }

    TEST_CASE("child colliders - a quiet group notices edits at the part, group, and owner") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs, still_world());
        const auto owner = f.spawn_box(math::vec3(0.0f), physics::motion_type::STATIC);
        const auto next = f.spawn_box(math::vec3(10.0f, 0.0f, 0.0f), physics::motion_type::STATIC);
        const auto group = f.create_at(math::vec3(1.0f, 0.0f, 0.0f));
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(group, scene::parent{owner}));
        const auto part = add_part(f, group, 2.0f);
        f.run_steps(4);
        REQUIRE(owner_at(f, 3.0f) == owner);
        REQUIRE_FALSE(f.physics.has_body(part));

        SUBCASE("edit the box") {
            f.world.get<physics::box_collider>(part)->offset.x = 1.0f;
            f.run_step();
            CHECK(owner_at(f, 4.0f) == owner);
        }
        SUBCASE("move the part") {
            f.world.get<scene::local_transform>(part)->position.x = 4.0f;
            f.run_step();
            CHECK(owner_at(f, 5.0f) == owner);
        }
        SUBCASE("turn the group") {
            f.world.get<scene::local_transform>(group)->rotation = math::quat(0.0f, 0.0f, 1.0f, 0.0f);
            f.run_step();
            CHECK(owner_at(f, -1.0f) == owner);
        }
        SUBCASE("remove the group transform") {
            CONJURE_REQUIRE_OK(f.world.remove<scene::local_transform>(group));
            f.run_step();
            CHECK(owner_at(f, 2.0f) == owner);
        }
        SUBCASE("reparent the part") {
            f.world.get<scene::parent>(part)->value = next;
            f.run_step();
            CHECK(owner_at(f, 12.0f) == next);
        }
        SUBCASE("reparent the group and then edit its former owner") {
            f.world.get<scene::parent>(group)->value = next;
            f.run_step();
            REQUIRE(owner_at(f, 13.0f) == next);
            f.run_steps(3);
            CONJURE_REQUIRE_OK(f.world.destroy_entity(owner));
            f.world.get<scene::local_transform>(next)->scale = math::vec3(2.0f);
            f.run_step();
            CHECK(owner_at(f, 16.0f) == next);
            CHECK_FALSE(above(f, 13.0f));
        }
        SUBCASE("scale the owner") {
            f.world.get<scene::local_transform>(owner)->scale = math::vec3(2.0f);
            f.run_step();
            CHECK(owner_at(f, 6.0f) == owner);
        }
        SUBCASE("make the owner a trigger") {
            f.world.get<physics::box_collider>(owner)->isTrigger = true;
            f.run_step();
            CHECK(owner_at(f, 3.0f) == part);
            return;
        }
        CHECK_FALSE(above(f, 3.0f));
        CONJURE_CHECK_OK(f.physics.validate());
    }

    TEST_CASE("child colliders - a newly joined group samples its formerly dormant owner's current scale") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs, still_world());
        const auto root = f.create_at(math::vec3(0.0f));
        const auto owner = f.spawn_box(math::vec3(0.0f), physics::motion_type::STATIC);
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(owner, scene::parent{root}));
        f.run_steps(4);
        f.world.get<scene::local_transform>(root)->scale = math::vec3(2.0f);
        f.run_steps(4);
        const auto group = f.create_at(math::vec3(1.0f, 0.0f, 0.0f));
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(group, scene::parent{owner}));
        const auto part = add_part(f, group, 2.0f);
        f.run_steps(4);
        REQUIRE(owner_at(f, 6.0f) == owner);
        REQUIRE_FALSE(f.physics.has_body(part));
        f.world.get<scene::local_transform>(root)->scale = math::vec3(1.0f);
        f.run_step();
        CHECK(owner_at(f, 3.0f) == owner);
        CHECK_FALSE(above(f, 6.0f));
    }

    TEST_CASE("child colliders - a quiet group notices switches and a nearer body") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs, still_world());
        const auto owner = f.spawn_box(math::vec3(0.0f), physics::motion_type::STATIC);
        const auto group = f.create_at(math::vec3(1.0f, 0.0f, 0.0f));
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(group, scene::parent{owner}));
        const auto part = add_part(f, group, 2.0f);
        f.run_steps(4);
        REQUIRE(owner_at(f, 3.0f) == owner);
        SUBCASE("switch the part") {
            CONJURE_REQUIRE_OK(f.world.add<scene::disabled>(part));
            f.run_steps(3);
            CHECK_FALSE(above(f, 3.0f));
            CONJURE_REQUIRE_OK(f.world.remove<scene::disabled>(part));
        }
        SUBCASE("switch the group") {
            CONJURE_REQUIRE_OK(f.world.add<scene::disabled>(group));
            f.run_steps(3);
            CHECK_FALSE(above(f, 3.0f));
            CONJURE_REQUIRE_OK(f.world.remove<scene::disabled>(group));
        }
        SUBCASE("switch the collider") {
            const auto id = f.registry.id_of<physics::box_collider>();
            CONJURE_REQUIRE_OK(f.world.set_component_enabled(part, id, false));
            f.run_steps(3);
            CHECK_FALSE(above(f, 3.0f));
            CONJURE_REQUIRE_OK(f.world.set_component_enabled(part, id, true));
        }
        SUBCASE("switch the owner body") {
            const auto id = f.registry.id_of<physics::rigid_body>();
            CONJURE_REQUIRE_OK(f.world.set_component_enabled(owner, id, false));
            f.run_steps(3);
            CHECK(owner_at(f, 3.0f) == part);
            CONJURE_REQUIRE_OK(f.world.set_component_enabled(owner, id, true));
        }
        SUBCASE("give the group its own body and remove it again") {
            physics::rigid_body body = {};
            body.motionType = physics::motion_type::STATIC;
            CONJURE_REQUIRE_OK(f.world.add<physics::rigid_body>(group, body));
            f.run_steps(3);
            CHECK(owner_at(f, 3.0f) == group);
            CONJURE_REQUIRE_OK(f.world.remove<physics::rigid_body>(group));
        }
        f.run_step();
        CHECK(owner_at(f, 3.0f) == owner);
        CHECK_FALSE(f.physics.has_body(part));
        CONJURE_CHECK_OK(f.physics.validate());
    }

    TEST_CASE("child colliders - a quiet group notices surface edits on either endpoint") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs, still_world());
        const auto owner = f.spawn_box(math::vec3(0.0f));
        const auto group = f.create_at(math::vec3(0.0f));
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(group, scene::parent{owner}));
        const auto part = add_part(f, group, 2.0f);
        physics::physics_material ice = {};
        ice.friction = 0.0f;
        CONJURE_REQUIRE_OK(f.world.add<physics::physics_material>(owner, ice));
        CONJURE_REQUIRE_OK(f.world.add<physics::physics_material>(part, ice));
        testing::log_capture logs = {};
        f.run_steps(4);
        REQUIRE(logs.count(core::log_level::WARN) == 0);
        f.world.get<physics::physics_material>(part)->friction = 1.0f;
        f.run_steps(3);
        CHECK(logs.contains("uses the physics material"));
        CHECK(logs.count(core::log_level::WARN) == 1);
        f.world.get<physics::physics_material>(owner)->friction = 1.0f;
        f.run_steps(3);
        f.world.get<physics::physics_material>(owner)->friction = 0.0f;
        f.run_steps(3);
        CHECK(logs.count(core::log_level::WARN) == 2);
    }

    TEST_CASE("child colliders - owner scale and layer apply once through a grouping node") {
        core::jobs::job_system jobs = {};
        auto settings = still_world();
        REQUIRE(settings.layers.add_layer(core::string_id("props")).has_value());
        physics_fixture f(jobs, settings);
        const auto base = f.spawn_box(
          math::vec3(1.0f, 0.0f, 0.0f),
          physics::motion_type::STATIC,
          math::vec3(0.5f),
          1
        );
        f.world.get<scene::local_transform>(base)->scale = math::vec3(2.0f, 2.0f, 1.0f);
        const auto group = f.create_at(math::vec3(1.0f, 0.0f, 0.0f));
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(group, scene::parent{base}));
        const auto part = add_part(f, group, 2.0f);
        f.world.get<physics::box_collider>(part)->offset.x = 1.0f;
        f.run_step();
        const auto hit = above(f, 9.8f);
        REQUIRE(hit.has_value());
        CHECK(hit->entity == base);
        CHECK(hit->layer == 1);
        CHECK(hit->distance == doctest::Approx(9.0f));
        CHECK_FALSE(above(f, 7.5f));
        f.world.get<physics::box_collider>(part)->offset.x = -1.0f;
        f.run_step();
        CHECK(owner_at(f, 5.0f) == base);
        CHECK_FALSE(above(f, 9.8f));
    }

    TEST_CASE("child colliders - switching off a piece after push retires its support but keeps its siblings") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs, still_world());
        const auto holder = f.spawn_box(math::vec3(0.0f));
        const auto first = add_part(f, holder, 3.0f);
        const auto other = add_part(f, holder, 6.0f);
        f.run_step();
        REQUIRE(owner_at(f, 3.0f) == holder);
        f.physics.push_transforms(STEP);
        CONJURE_REQUIRE_OK(f.world.add<scene::inactive>(first));
        f.physics.step(STEP);
        f.physics.pull_transforms();
        f.physics.collect_contact_events();
        CHECK_FALSE(above(f, 3.0f));
        CHECK(owner_at(f, 6.0f) == holder);
        CONJURE_REQUIRE_OK(f.world.remove<scene::inactive>(first));
        const auto id = f.registry.id_of<physics::box_collider>();
        CONJURE_REQUIRE_OK(f.world.set_component_enabled(other, id, false));
        f.run_step();
        CHECK(owner_at(f, 3.0f) == holder);
        CHECK_FALSE(above(f, 6.0f));
        CONJURE_CHECK_OK(f.physics.validate());
    }

    TEST_CASE("child colliders - the last solid leaves every query before the next step") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs, still_world());
        const auto owner = f.spawn_box(math::vec3(0.0f), physics::motion_type::STATIC);
        const auto rail = add_part(f, owner, 3.0f);
        physics::sphere_collider trigger = {};
        trigger.isTrigger = true;
        CONJURE_REQUIRE_OK(f.world.add<physics::sphere_collider>(rail, trigger));
        f.physics.push_transforms(STEP);
        REQUIRE(owner_at(f, 3.0f) == owner);
        SUBCASE("remove the last solid") {
            CONJURE_REQUIRE_OK(f.world.remove<physics::box_collider>(rail));
        }
        SUBCASE("disable the last solid") {
            const auto id = f.registry.id_of<physics::box_collider>();
            CONJURE_REQUIRE_OK(f.world.set_component_enabled(rail, id, false));
        }
        CHECK_FALSE(above(f, 3.0f));
        const auto sensor = above(f, 3.0f, true);
        REQUIRE(sensor.has_value());
        CHECK(sensor->entity == rail);
        CHECK(sensor->isTrigger);
        const math::vec3 center(3.0f, 0.0f, 0.0f);
        const math::ray ray = {center + math::vec3(0.0f, 3.0f, 0.0f), math::vec3(0.0f, -1.0f, 0.0f)};
        std::array<physics::raycast_hit, 1> hits = {};
        CHECK(f.physics.raycast_all(ray, 6.0f, hits) == 0);
        math::transform start = {};
        start.position = ray.origin;
        CHECK_FALSE(f.physics.shape_cast(physics::sphere_shape_desc{}, start, ray.direction, 6.0f));
        std::array<ecs::entity, 1> owners = {};
        const math::quat identity(1.0f, 0.0f, 0.0f, 0.0f);
        CHECK(f.physics.overlap_sphere(center, 0.2f, owners) == 0);
        CHECK(f.physics.overlap_box(center, math::vec3(0.2f), identity, owners) == 0);
        f.physics.step(STEP);
        f.physics.pull_transforms();
        f.physics.collect_contact_events();
        CHECK_FALSE(above(f, 3.0f));
        CHECK(owner_at(f, 0.0f) == owner);
        f.run_step();
        CHECK_FALSE(above(f, 3.0f));
        CONJURE_CHECK_OK(f.physics.validate());
    }

    TEST_CASE("child colliders - swapping the sole piece keeps a falling body awake") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto crate = f.create_at(math::vec3(0.0f, 4.0f, 0.0f));
        physics::rigid_body body = {};
        body.flags |= physics::rigid_body_flags::START_ASLEEP;
        CONJURE_REQUIRE_OK(f.world.add<physics::rigid_body>(crate, body));
        const auto panel = add_part(f, crate, 0.0f);
        f.run_step();
        REQUIRE(f.settled(crate));
        CONJURE_REQUIRE_OK(f.physics.wake(crate));
        f.run_steps(4);
        const f32 height = f.position_of(crate).y;
        REQUIRE(height < 4.0f);
        CONJURE_REQUIRE_OK(f.world.remove<physics::box_collider>(panel));
        CONJURE_REQUIRE_OK(f.world.add<physics::sphere_collider>(panel));
        f.run_step();
        CHECK_FALSE(f.physics.is_sleeping(crate));
        CHECK(f.position_of(crate).y < height);
    }

    TEST_CASE("child colliders - switching the owner back on with the same piece preserves sleep") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto crate = f.create_at(math::vec3(0.0f, 4.0f, 0.0f));
        physics::rigid_body body = {};
        body.flags |= physics::rigid_body_flags::START_ASLEEP;
        CONJURE_REQUIRE_OK(f.world.add<physics::rigid_body>(crate, body));
        (void)add_part(f, crate, 0.0f);
        f.run_step();
        REQUIRE(f.settled(crate));
        CONJURE_REQUIRE_OK(f.world.add<scene::disabled>(crate));
        REQUIRE_FALSE(f.physics.has_body(crate));
        CONJURE_REQUIRE_OK(f.world.remove<scene::disabled>(crate));
        f.run_step();
        CHECK(f.settled(crate));
        CHECK(f.position_of(crate).y == doctest::Approx(4.0f));
    }

    TEST_CASE("child colliders - replacing a sleeping crate's only piece wakes it above the floor") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        (void)f.spawn_ground();
        const auto crate = f.create_at(math::vec3(0.0f, 0.5f, 0.0f));
        physics::rigid_body body = {};
        body.flags |= physics::rigid_body_flags::START_ASLEEP;
        CONJURE_REQUIRE_OK(f.world.add<physics::rigid_body>(crate, body));
        const auto panel = add_part(f, crate, 0.0f);
        f.run_step();
        REQUIRE(f.settled(crate));
        CONJURE_REQUIRE_OK(f.world.remove<physics::box_collider>(panel));
        physics::sphere_collider smaller = {};
        smaller.radius = 0.25f;
        CONJURE_REQUIRE_OK(f.world.add<physics::sphere_collider>(panel, smaller));
        f.run_step();
        CHECK_FALSE(f.physics.is_sleeping(crate));
        CHECK(f.position_of(crate).y < 0.5f);
    }

    TEST_CASE("child colliders - swapping the sole piece expires a lift's completed move") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto lift = f.create_at(math::vec3(0.0f));
        physics::rigid_body body = {};
        body.motionType = physics::motion_type::KINEMATIC;
        CONJURE_REQUIRE_OK(f.world.add<physics::rigid_body>(lift, body));
        const auto plate = add_part(f, lift, 0.0f);
        f.run_step();
        math::transform target = {};
        target.position.y = 0.1f;
        target.rotation = glm::angleAxis(0.1f, math::vec3(0.0f, 1.0f, 0.0f));
        CONJURE_REQUIRE_OK(f.physics.move_kinematic(lift, target));
        f.run_step();
        REQUIRE(f.position_of(lift).y == doctest::Approx(target.position.y));
        CONJURE_REQUIRE_OK(f.world.remove<physics::box_collider>(plate));
        CONJURE_REQUIRE_OK(f.world.add<physics::sphere_collider>(plate));
        f.run_steps(3);
        const auto &stopped = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(lift));
        CHECK(stopped.linearVelocity == math::vec3(0.0f));
        CHECK(stopped.angularVelocity == math::vec3(0.0f));
        CHECK(f.position_of(lift).y == doctest::Approx(target.position.y));
    }

    TEST_CASE("child colliders - a burst of removals leaves no contact on the very next step") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs, still_world());
        const auto owner = f.spawn_box(math::vec3(0.0f), physics::motion_type::STATIC);
        std::array<ecs::entity, 32> parts = {};
        for (usize i = 0; i < parts.size(); ++i) {
            parts[i] = add_part(f, owner, 2.0f + static_cast<f32>(i) * 2.0f);
        }
        const auto load = f.spawn_box(math::vec3(2.0f, 0.95f, 0.0f));
        f.physics.push_transforms(STEP);
        REQUIRE(owner_at(f, 4.0f) == owner);
        for (const auto part : parts) {
            CONJURE_REQUIRE_OK(f.world.destroy_entity(part));
        }
        CHECK_FALSE(above(f, 4.0f));
        CHECK(owner_at(f, 2.0f) == load);
        f.physics.step(STEP);
        f.physics.pull_transforms();
        f.physics.collect_contact_events();
        CHECK(f.physics.contact_events().empty());
        CHECK(owner_at(f, 0.0f) == owner);
        CHECK_FALSE(above(f, 4.0f));
        f.run_step();
        CHECK(f.physics.body_count() == 2);
        CONJURE_CHECK_OK(f.physics.validate());
    }

    TEST_CASE("child colliders - owner recreation reconnects only its own surviving sensors") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs, still_world());
        const auto owner = f.create_at(math::vec3(0.0f));
        CONJURE_REQUIRE_OK(f.world.add<physics::rigid_body>(owner));
        const auto solid = add_part(f, owner, 0.0f);
        const auto left = add_part(f, owner, -0.3f, true);
        const auto right = add_part(f, owner, 0.3f, true);
        for (const auto sensor : {left, right}) {
            f.world.get<physics::box_collider>(sensor)->halfExtents = math::vec3(0.1f);
        }
        const auto other = f.spawn_box(math::vec3(10.0f, 0.0f, 0.0f));
        const auto otherSensor = add_part(f, other, 0.0f, true);
        std::array<ecs::entity, 64> unrelated = {};
        std::array<ecs::entity, 64> parts = {};
        for (usize i = 0; i < unrelated.size(); ++i) {
            const auto pos = math::vec3(20.0f + 5.0f * static_cast<f32>(i), 0.0f, 0.0f);
            unrelated[i] = f.spawn_box(pos, physics::motion_type::STATIC);
            parts[i] = add_part(f, unrelated[i], 2.0f);
        }
        f.run_step();
        REQUIRE(f.physics.contact_events().empty());
        for (usize i = 0; i < unrelated.size(); ++i) {
            CONJURE_REQUIRE_OK(f.world.destroy_entity(unrelated[i]));
            CONJURE_REQUIRE_OK(f.world.destroy_entity(parts[i]));
        }
        CONJURE_REQUIRE_OK(f.world.destroy_entity(solid));
        REQUIRE_FALSE(f.physics.has_body(owner));
        (void)add_part(f, owner, 0.0f);
        f.run_step();
        REQUIRE(f.physics.has_body(owner));
        CHECK(f.physics.contact_events().empty());
        CHECK(f.physics.has_body(left));
        CHECK(f.physics.has_body(right));
        CHECK(f.physics.has_body(otherSensor));
        CONJURE_REQUIRE_OK(f.world.destroy_entity(right));
        CONJURE_REQUIRE_OK(f.world.destroy_entity(owner));
        f.run_step();
        CHECK(f.physics.has_body(left));
        CHECK(f.physics.has_body(otherSensor));
        CHECK(f.physics.contact_events().empty());
        CONJURE_CHECK_OK(f.physics.validate());
    }

    TEST_CASE("child colliders - an ignored folder covers joined pieces switched on later") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto owner = f.spawn_box(math::vec3(0.0f), physics::motion_type::STATIC);
        const auto shields = f.create_at(math::vec3(0.0f));
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(shields, scene::parent{owner}));
        const auto left = add_part(f, shields, -3.0f);
        const auto right = add_part(f, shields, 3.0f);
        const auto id = f.registry.id_of<physics::box_collider>();
        CONJURE_REQUIRE_OK(f.world.set_component_enabled(right, id, false));
        f.run_step();
        const auto first = above(f, -3.0f);
        REQUIRE(first.has_value());
        REQUIRE(first->entity == owner);
        REQUIRE(first->part == left);
        REQUIRE_FALSE(above(f, 3.0f));

        const auto low = f.spawn_box(math::vec3(-3.0f, 1.0f, 0.0f));
        const auto high = f.spawn_box(math::vec3(3.0f, 3.0f, 0.0f));
        REQUIRE(f.physics.ignore_collision(shields, low));
        REQUIRE(f.physics.ignore_collision(shields, high));
        f.run_steps(10);
        CHECK(f.position_of(low).y < 0.95f);
        REQUIRE(f.position_of(high).y > 2.5f);

        // Only the collider switch changes. The folder and the two ignored pairs stay in place.
        CONJURE_REQUIRE_OK(f.world.set_component_enabled(right, id, true));
        f.run_steps(75);
        CHECK(f.position_of(low).y < -1.0f);
        CHECK(f.position_of(high).y < -1.0f);
        const auto second = above(f, 3.0f);
        REQUIRE(second.has_value());
        CHECK(second->entity == owner);
        CHECK(second->part == right);
    }

    TEST_CASE("child colliders - ignore a joined piece or its entire body without changing queries") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto floor = f.spawn_box(math::vec3(0.0f), physics::motion_type::STATIC);
        const auto left = add_part(f, floor, -3.0f);
        const auto right = add_part(f, floor, 3.0f);
        const auto player = f.spawn_character(math::vec3(-3.0f, 1.0f, 0.0f));
        const auto crate = f.spawn_box(math::vec3(3.0f, 1.0f, 0.0f));
        f.run_steps(150);
        REQUIRE(f.settled(crate));
        REQUIRE(f.physics.ignore_collision(left, player));
        REQUIRE(f.physics.ignore_collision(left, crate));
        f.run_steps(60);
        CHECK(f.position_of(player).y < -1.0f);
        CHECK(std::abs(f.position_of(crate).y - 1.0f) < 0.05f);
        REQUIRE(f.physics.ignore_collision(crate, floor));
        f.run_steps(60);
        CHECK(f.position_of(crate).y < -1.0f);
        const auto hit = above(f, 3.0f);
        REQUIRE(hit.has_value());
        CHECK(hit->part == right);
    }

    TEST_CASE("child colliders - ignoring a body includes its joined sensors") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs, still_world());
        const auto owner = f.spawn_box(math::vec3(0.0f));
        const auto sensor = add_part(f, owner, 3.0f, true);
        const auto box = f.spawn_box(math::vec3(3.0f, 0.0f, 0.0f));
        SUBCASE("name the owner") {
            REQUIRE(f.physics.ignore_collision(owner, box));
        }
        SUBCASE("name the sensor") {
            REQUIRE(f.physics.ignore_collision(box, sensor));
        }
        f.run_step();
        CHECK(f.physics.contact_events().empty());
        REQUIRE(f.physics.ignore_collision(box, sensor, false));
        REQUIRE(f.physics.ignore_collision(box, owner, false));
        f.run_step();
        REQUIRE(f.physics.contact_events().size() == 1);
        CHECK(f.physics.contact_events().front().kind == physics::contact_kind::TRIGGER_ENTER);
    }

    TEST_CASE("child colliders - a sensor never touches its owner and keeps its own identity with outsiders") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs, still_world());
        const auto cart = f.spawn_box(math::vec3(0.0f));
        const auto sensor = add_part(f, cart, 0.0f, true);
        f.world.get<physics::box_collider>(sensor)->halfExtents = math::vec3(4.0f);
        const auto rail = add_part(f, cart, 2.0f);
        const auto load = f.spawn_box(math::vec3(3.5f, 0.0f, 0.0f));
        f.run_step();
        CHECK_FALSE(f.physics.has_body(rail));
        const auto hit = above(f, -2.0f, true);
        REQUIRE(hit.has_value());
        CHECK(hit->entity == sensor);
        CHECK(hit->isTrigger);
        const auto events = f.physics.contact_events();
        REQUIRE(events.size() == 1);
        CHECK(events[0].kind == physics::contact_kind::TRIGGER_ENTER);
        const auto other = events[0].a == sensor ? events[0].b : events[0].a;
        CHECK(other == load);
        CHECK((events[0].a == sensor || events[0].b == sensor));
    }

    TEST_CASE("child colliders - an all-trigger owner leaves a solid child separate and warns once") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs, still_world());
        const auto parent = f.spawn_box(math::vec3(0.0f));
        f.world.get<physics::box_collider>(parent)->isTrigger = true;
        const auto child = add_part(f, parent, 3.0f);
        testing::log_capture logs = {};
        f.run_steps(4);
        CHECK(logs.contains("TRIGGER_PARENT"));
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(owner_at(f, 3.0f) == child);
        CHECK_FALSE(above(f, 0.0f));
        f.world.get<physics::box_collider>(parent)->isTrigger = false;
        f.run_step();
        CHECK(owner_at(f, 3.0f) == parent);
        CONJURE_CHECK_OK(f.physics.validate());
    }

    TEST_CASE("child colliders - a mixed child keeps its own sensor alongside a solid contribution") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs, still_world());
        const auto parent = f.spawn_box(math::vec3(0.0f));
        const auto part = add_part(f, parent, 3.0f);
        physics::sphere_collider trigger = {};
        trigger.isTrigger = true;
        trigger.offset.x = 2.0f;
        CONJURE_REQUIRE_OK(f.world.add<physics::sphere_collider>(part, trigger));
        f.run_step();
        CHECK(owner_at(f, 3.0f) == parent);
        CHECK_FALSE(above(f, 5.0f));
        const auto sensor = above(f, 5.0f, true);
        REQUIRE(sensor.has_value());
        CHECK(sensor->isTrigger);
        CHECK(sensor->entity == part);
        f.world.get<physics::box_collider>(parent)->isTrigger = true;
        testing::log_capture logs = {};
        f.run_step();
        CHECK(logs.contains("TRIGGER_PARENT"));
        CHECK(logs.contains("MIXED_TRIGGER_FLAGS"));
        CHECK(owner_at(f, 3.0f) == part);
        CHECK(f.physics.body_count() == 2);
    }

    TEST_CASE("child colliders - a character blocks attachment until its controller switches off") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs, still_world());
        const auto base = f.spawn_box(math::vec3(0.0f));
        const auto walker = f.spawn_character(math::vec3(3.0f, 0.0f, 0.0f));
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(walker, scene::parent{base}));
        const auto part = add_part(f, walker, 2.0f);
        f.run_step();
        CHECK(owner_at(f, 5.0f) == part);
        const auto id = f.registry.id_of<physics::character_controller>();
        CONJURE_REQUIRE_OK(f.world.set_component_enabled(walker, id, false));
        f.run_step();
        CHECK(owner_at(f, 5.0f) == base);
    }

    TEST_CASE("child colliders - a hinge and its collision exclusion survive removal between push and step") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto beam = f.spawn_box(math::vec3(0.0f), physics::motion_type::STATIC);
        const auto end = add_part(f, beam, 4.0f);
        const auto load = f.spawn_box(math::vec3(0.0f));
        physics::joint hinge = {};
        hinge.toWorld = false;
        hinge.other = beam;
        CONJURE_REQUIRE_OK(f.world.add<physics::joint>(load, hinge));
        f.run_steps(3);
        REQUIRE(f.physics.joint_pose(load).has_value());
        f.physics.push_transforms(STEP);
        CONJURE_REQUIRE_OK(f.world.destroy_entity(end));
        f.physics.step(STEP);
        f.physics.pull_transforms();
        f.physics.collect_contact_events();
        CHECK(f.physics.joint_pose(load).has_value());
        CHECK(f.physics.contact_events().empty());
        CHECK(glm::length(f.position_of(load)) < 0.001f);
        f.run_steps(3);
        CHECK(glm::length(f.position_of(load)) < 0.001f);
    }

    TEST_CASE("child colliders - moving a static hook's part keeps the connected sleeper and joint frame") {
        core::jobs::job_system jobs = {};
        using kind_type = physics::joint_kind;
        for (const auto kind : {kind_type::HINGE, kind_type::SLIDER, kind_type::FIXED, kind_type::DISTANCE}) {
            CAPTURE(static_cast<u32>(kind));
            physics_fixture f(jobs, still_world());
            const auto hook = f.spawn_box(math::vec3(0.0f, 5.0f, 0.0f), physics::motion_type::STATIC);
            const auto arm = add_part(f, hook, 2.0f);
            const auto load = f.spawn_box(math::vec3(0.0f));
            f.world.get<physics::rigid_body>(load)->flags |= physics::rigid_body_flags::START_ASLEEP;
            physics::joint link = {};
            link.kind = kind;
            link.toWorld = false;
            link.other = hook;
            link.minimumLength = 5.0f;
            link.maximumLength = 5.0f;
            CONJURE_REQUIRE_OK(f.world.add<physics::joint>(load, link));
            f.run_steps(3);
            REQUIRE(f.settled(load));
            REQUIRE(f.physics.joint_pose(load).has_value());
            for (u32 move = 0; move < 5; ++move) {
                f.world.get<scene::local_transform>(arm)->position.x += 0.5f;
                f.run_step();
                CHECK(f.settled(load));
            }
            CONJURE_REQUIRE_OK(f.physics.wake(load));
            f.run_steps(10);
            CHECK(glm::length(f.position_of(load)) < 0.001f);
        }
    }

    TEST_CASE("child colliders - changing the owner's scale rebuilds a scaled hinge anchor") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs, still_world());
        const auto owner = f.spawn_box(math::vec3(0.0f));
        (void)add_part(f, owner, 2.0f);
        physics::joint link = {};
        link.anchor.x = 1.0f;
        CONJURE_REQUIRE_OK(f.world.add<physics::joint>(owner, link));
        f.run_step();
        const auto start = f.physics.joint_pose(owner);
        REQUIRE(start.has_value());
        REQUIRE(start->pivot.x == doctest::Approx(1.0f));
        f.world.get<scene::local_transform>(owner)->scale = math::vec3(2.0f);
        f.physics.push_transforms(STEP);
        const auto changed = f.physics.joint_pose(owner);
        REQUIRE(changed.has_value());
        CHECK(changed->pivot.x == doctest::Approx(2.0f));
    }

    TEST_CASE("child colliders - a joint binds the body with a child shape and waits on its former endpoint") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs, still_world());
        const auto body = f.create_at(math::vec3(0.0f));
        CONJURE_REQUIRE_OK(f.world.add<physics::rigid_body>(body));
        const auto part = add_part(f, body, 1.0f);
        f.world.get<scene::local_transform>(body)->scale.x = 2.0f;
        physics::joint pivot = {};
        pivot.anchor.x = 1.0f;
        CONJURE_REQUIRE_OK(f.world.add<physics::joint>(body, pivot));
        const auto box = f.spawn_box(math::vec3(5.0f, 0.0f, 0.0f));
        physics::joint link = {};
        link.toWorld = false;
        link.other = part;
        CONJURE_REQUIRE_OK(f.world.add<physics::joint>(box, link));
        f.run_step();
        const auto placed = f.physics.joint_pose(body);
        REQUIRE(placed.has_value());
        CHECK(placed->pivot.x == doctest::Approx(2.0f));
        CHECK_FALSE(f.physics.joint_pose(box).has_value());
        CONJURE_CHECK_OK(f.physics.validate());
    }

    TEST_CASE("child colliders - moving a part never repeats a standing shape warning") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs, still_world());
        const auto body = f.spawn_box(math::vec3(0.0f));
        const auto moving = add_part(f, body, 2.0f);
        const auto other = f.create_at(math::vec3(5.0f, 0.0f, 0.0f));
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(other, scene::parent{body}));
        testing::log_capture logs = {};
        SUBCASE("sheared moving child") {
            f.world.get<scene::local_transform>(body)->scale.x = 2.0f;
            f.world.get<scene::local_transform>(moving)->rotation = math::quat(0.9238795f, 0.0f, 0.0f, 0.3826834f);
        }
        SUBCASE("unchanged sphere with refused scale") {
            f.world.get<scene::local_transform>(other)->scale.x = 2.0f;
            CONJURE_REQUIRE_OK(f.world.add<physics::sphere_collider>(other));
        }
        SUBCASE("mixed flags on the owner") {
            physics::sphere_collider sensor = {};
            sensor.isTrigger = true;
            CONJURE_REQUIRE_OK(f.world.add<physics::sphere_collider>(body, sensor));
        }
        SUBCASE("a mesh under a dynamic owner never waits") {
            physics::mesh_collider mesh = {};
            mesh.mesh = assets::asset_ref<physics::collision_mesh_asset>(core::uuid(4, 1));
            CONJURE_REQUIRE_OK(f.world.add<physics::mesh_collider>(other, mesh));
        }
        for (u32 step = 0; step < 10; ++step) {
            f.world.get<scene::local_transform>(moving)->position.x += 0.1f;
            f.run_step();
        }
        CHECK(f.physics.has_body(body));
        if (f.world.has<physics::mesh_collider>(other)) {
            CHECK(logs.contains("UNSUPPORTED_SHAPE_FOR_MOTION"));
            CHECK_FALSE(above(f, 5.0f));
        }
        CHECK(logs.count(core::log_level::WARN) == 1);
    }

    TEST_CASE("child colliders - a nonfinite placement cannot repeatedly wake its owner") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs, still_world());
        const auto body = f.spawn_box(math::vec3(0.0f));
        const auto part = add_part(f, body, 2.0f);
        f.run_step();
        testing::log_capture logs = {};
        f.world.get<scene::local_transform>(part)->position.x = std::numeric_limits<f32>::quiet_NaN();
        f.run_step();
        CONJURE_REQUIRE_OK(f.physics.sleep(body));
        f.run_steps(10);
        CHECK(f.settled(body));
        CHECK_FALSE(above(f, 2.0f));
        CHECK(logs.count(core::log_level::WARN) == 1);
        // An edit that leaves the placement invalid changes nothing the body could notice.
        f.world.get<scene::local_transform>(part)->position.y = 1.0f;
        f.run_step();
        CHECK(f.settled(body));
        CHECK(logs.count(core::log_level::WARN) == 1);
        f.world.get<scene::local_transform>(part)->position = math::vec3(2.0f, 0.0f, 0.0f);
        f.run_step();
        CHECK(owner_at(f, 2.0f) == body);
    }

    TEST_CASE("child colliders - unsupported shear keeps the unscaled shape at the transformed location") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs, still_world());
        const auto body = f.spawn_box(math::vec3(0.0f), physics::motion_type::STATIC);
        f.world.get<scene::local_transform>(body)->scale.x = 3.0f;
        const auto part = add_part(f, body, 2.0f);
        f.world.get<scene::local_transform>(part)->rotation = math::quat(0.9238795f, 0.0f, 0.0f, 0.3826834f);
        testing::log_capture logs = {};
        f.run_steps(3);
        CHECK(logs.contains("INVALID_SHAPE_SCALE"));
        CHECK(owner_at(f, 6.0f) == body);
        CHECK_FALSE(above(f, 7.0f));
    }

    TEST_CASE("child colliders - ignore skips a mixed child and keeps the next part in every query") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs, still_world());
        const auto body = f.spawn_box(math::vec3(0.0f), physics::motion_type::STATIC);
        const auto front = add_part(f, body, 5.0f);
        const auto rear = add_part(f, body, 2.0f);
        SUBCASE("solid only") {
            CHECK_FALSE(f.world.has<physics::sphere_collider>(front));
        }
        SUBCASE("solid and sensor") {
            physics::sphere_collider sensor = {};
            sensor.isTrigger = true;
            CONJURE_REQUIRE_OK(f.world.add<physics::sphere_collider>(front, sensor));
        }
        f.run_step();
        const math::ray ray = {math::vec3(8.0f, 0.0f, 0.0f), math::vec3(-1.0f, 0.0f, 0.0f)};
        physics::query_filter filter = {};
        filter.ignore = front;
        filter.includeTriggers = true;
        const auto hit = f.physics.raycast(ray, 12.0f, filter);
        REQUIRE(hit.has_value());
        CHECK(hit->part == rear);
        std::array<physics::raycast_hit, 4> hits = {};
        REQUIRE(f.physics.raycast_all(ray, 12.0f, hits, filter) == 2);
        CHECK(hits[0].part == rear);
        CHECK(hits[1].part == body);
        math::transform start = {};
        start.position = ray.origin;
        const auto sweep = f.physics.shape_cast(physics::sphere_shape_desc{}, start, ray.direction, 12.0f, filter);
        REQUIRE(sweep.has_value());
        CHECK(sweep->part == rear);
        std::array<ecs::entity, 3> owners = {};
        std::array<ecs::entity, 3> parts = {};
        const math::vec3 center(3.5f, 0.0f, 0.0f);
        REQUIRE(f.physics.overlap_sphere(center, 1.6f, owners, filter, parts) == 1);
        CHECK(parts[0] == rear);
        const math::quat identity(1.0f, 0.0f, 0.0f, 0.0f);
        REQUIRE(f.physics.overlap_box(center, math::vec3(1.6f), identity, owners, filter, parts) == 1);
        CHECK(parts[0] == rear);
        const math::vec3 onlyFront(5.0f, 0.0f, 0.0f);
        CHECK(f.physics.overlap_sphere(onlyFront, 0.2f, owners, filter) == 0);
        CHECK(f.physics.overlap_box(onlyFront, math::vec3(0.2f), identity, owners, filter) == 0);
        filter.ignore = body;
        filter.includeTriggers = false;
        CHECK_FALSE(f.physics.raycast(ray, 12.0f, filter));
        CHECK(f.physics.raycast_all(ray, 12.0f, hits, filter) == 0);
        CHECK_FALSE(f.physics.shape_cast(physics::sphere_shape_desc{}, start, ray.direction, 12.0f, filter));
        CHECK(f.physics.overlap_sphere(center, 1.6f, owners, filter) == 0);
        CHECK(f.physics.overlap_box(center, math::vec3(1.6f), identity, owners, filter) == 0);
    }

    TEST_CASE("child colliders - casts name the object hit and overlaps choose the first contributing part") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs, still_world());
        const auto owner = f.spawn_box(math::vec3(0.0f), physics::motion_type::STATIC);
        const auto front = add_part(f, owner, 5.0f);
        const auto rear = add_part(f, owner, 2.0f);
        CONJURE_REQUIRE_OK(f.world.add<physics::sphere_collider>(front));
        f.world.get<physics::sphere_collider>(front)->offset.y = 2.0f;
        f.run_step();
        const auto own = above(f, 0.0f);
        REQUIRE(own.has_value());
        CHECK(own->part == owner);
        const auto sphere = above(f, 5.0f);
        REQUIRE(sphere.has_value());
        CHECK(sphere->entity == owner);
        CHECK(sphere->part == front);
        math::transform start = {};
        start.position = math::vec3(2.0f, 4.0f, 0.0f);
        const math::vec3 down(0.0f, -1.0f, 0.0f);
        const auto cast = f.physics.shape_cast(physics::sphere_shape_desc{}, start, down, 10.0f);
        REQUIRE(cast.has_value());
        CHECK(cast->entity == owner);
        CHECK(cast->part == rear);
        std::array<physics::raycast_hit, 4> hits = {};
        const math::ray ray = {math::vec3(8.0f, 0.0f, 0.0f), math::vec3(-1.0f, 0.0f, 0.0f)};
        REQUIRE(f.physics.raycast_all(ray, 12.0f, hits) == 3);
        CHECK(hits[0].part == front);
        CHECK(hits[1].part == rear);
        CHECK(hits[2].part == owner);
        std::array<ecs::entity, 1> owners = {};
        std::array<ecs::entity, 1> parts = {};
        const math::vec3 center(3.5f, 0.0f, 0.0f);
        REQUIRE(f.physics.overlap_sphere(center, 1.6f, owners, {}, parts) == 1);
        CHECK(owners[0] == owner);
        CHECK(parts[0] == front);
        const math::quat rotation(1.0f, 0.0f, 0.0f, 0.0f);
        REQUIRE(f.physics.overlap_box(center, math::vec3(4.0f), rotation, owners, {}, parts) == 1);
        CHECK(owners[0] == owner);
        CHECK(parts[0] == owner);
        CONJURE_REQUIRE_OK(f.world.remove<physics::box_collider>(owner));
        CONJURE_REQUIRE_OK(f.world.destroy_entity(front));
        f.run_step();
        const auto remaining = above(f, 2.0f);
        REQUIRE(remaining.has_value());
        CHECK(remaining->entity == owner);
        CHECK(remaining->part == rear);
    }
}
