#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/doctest.h"

#include "physics_test_fixture.h"

#include "conjure/core/jobs/job_system.h"
#include "conjure/core/math.h"
#include "conjure/physics/character_controller.h"
#include "conjure/physics/components.h"
#include "conjure/physics/contact_events.h"
#include "conjure/scene/components.h"

#include <algorithm>
#include <cmath>
#include <vector>

using namespace conjure;
using namespace physics_test;

namespace {
    ecs::entity plank(physics_fixture &f, ecs::entity owner, f32 x, f32 y) {
        const auto part = f.create_at(math::vec3(x, y, 0.0f));
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(part, scene::parent{owner}));
        physics::box_collider box = {};
        box.halfExtents = math::vec3(0.5f, 0.1f, 2.0f);
        box.oneWay = physics::one_way_face::UP;
        CONJURE_REQUIRE_OK(f.world.add<physics::box_collider>(part, box));
        return part;
    }

    ecs::entity one_way_deck(physics_fixture &f) {
        const auto ground = f.spawn_ground();
        auto &box = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(ground));
        box.oneWay = physics::one_way_face::UP;
        return ground;
    }
}

TEST_SUITE("physics/one_way_platforms") {

    TEST_CASE("one_way - solid side matches a plain deck through loads turns edits and substeps") {
        core::jobs::job_system jobs = {};
        for (const u32 steps : {1u, 2u, 4u}) {
            CAPTURE(steps);
            auto settings = test_settings();
            settings.collisionSteps = steps;
            const auto trace = [&](bool enabled) {
                physics_fixture f(jobs, settings);
                const auto floor = enabled ? one_way_deck(f) : f.spawn_ground();
                std::vector<ecs::entity> actors = {};
                std::vector<ecs::entity> turning = {};
                std::vector<ecs::entity> stopped = {};
                std::vector<math::vec3> positions = {};
                for (const f32 height : {0.2f, 1.0f, 5.0f}) {
                    const f32 x = 3.0f * height;
                    actors.push_back(f.spawn_character(math::vec3(x, height, -3.0f)));
                    actors.push_back(f.spawn_sphere(math::vec3(x, height + 0.5f, -6.0f)));
                    actors.push_back(f.spawn_box(math::vec3(x, height + 0.5f, -9.0f)));
                    for (const f32 offset : {0.0f, 0.011f, 0.023f}) {
                        const f32 z = 3.0f + 150.0f * offset;
                        const auto box = f.spawn_box(math::vec3(x, 0.5f + height + offset, z));
                        stopped.push_back(box);
                        actors.push_back(box);
                    }
                }
                for (const f32 speed : {20.0f, 30.0f}) {
                    for (const f32 angle : {0.0f, 0.2f, 0.65f, 0.9f}) {
                        const auto box = f.spawn_box(math::vec3(-speed, 1.5f + angle, 25.0f * angle));
                        auto &pose = CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::local_transform>(box));
                        pose.rotation = glm::angleAxis(angle, math::vec3(1.0f, 0.0f, 0.0f));
                        CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(box)).angularVelocity.x = speed;
                        turning.push_back(box);
                    }
                }
                for (const f32 depth : {0.01f, 0.03f}) {
                    actors.push_back(f.spawn_box(math::vec3(-depth * 200.0f, 0.5f - depth, 0.0f)));
                    actors.push_back(f.spawn_character(math::vec3(-depth * 200.0f, -depth, 3.0f)));
                }
                for (u32 step = 0; step < 100; ++step) {
                    f.run_step();
                    for (const auto actor : actors) {
                        const auto position = f.position_of(actor);
                        REQUIRE(position.y >= -0.06f);
                        positions.push_back(position);
                    }
                    for (const auto box : turning) {
                        const auto position = f.position_of(box);
                        REQUIRE(position.y > 0.25f);
                        positions.push_back(position);
                    }
                    std::erase_if(stopped, [&](ecs::entity actor) {
                        if (f.position_of(actor).y >= 0.5f) {
                            return false;
                        }
                        CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(actor, math::vec3(0.0f)));
                        return true;
                    });
                }
                auto &size = CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::local_transform>(actors.back()));
                size.scale = math::vec3(1.1f);
                CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::local_transform>(actors[2])).scale = math::vec3(1.1f);
                for (const f32 rise : {0.5f, 1.0f, 3.0f}) {
                    for (u32 i = 0; i < 12; ++i) {
                        CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::local_transform>(floor)).position.y += rise * STEP;
                        f.run_step();
                        positions.push_back(f.position_of(actors[2]));
                        positions.push_back(f.position_of(actors[0]));
                    }
                }
                return positions;
            };
            const auto plain = trace(false);
            const auto deck = trace(true);
            REQUIRE(deck.size() == plain.size());
            for (std::size_t i = 0; i < deck.size(); ++i) {
                CAPTURE(i);
                REQUIRE(glm::length(deck[i] - plain[i]) <= 0.001f);
            }
        }
    }

    TEST_CASE("one_way - a landed crate bears a second landing like an ordinary floor") {
        core::jobs::job_system jobs = {};
        for (const f32 mass : {1.0f, 10.0f}) {
            for (const f32 height : {0.5f, 1.0f, 3.0f}) {
                CAPTURE(mass);
                CAPTURE(height);
                const auto trace = [&](bool enabled) {
                    physics_fixture f(jobs);
                    (void)(enabled ? one_way_deck(f) : f.spawn_ground());
                    std::vector<ecs::entity> boxes = {};
                    std::vector<f32> positions = {};
                    for (const f32 x : {-3.0f, 0.0f, 3.0f}) {
                        boxes.push_back(f.spawn_box(math::vec3(x, 1.4f, 0.0f)));
                    }
                    f.run_steps(45);
                    for (const auto box : boxes) {
                        const f32 x = f.position_of(box).x;
                        const auto top = f.spawn_box(math::vec3(x, height + 1.5f + x * 0.006f, 0.0f));
                        CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(top)).mass = mass;
                    }
                    for (u32 i = 0; i < 90; ++i) {
                        f.run_step();
                        for (const auto box : boxes) {
                            positions.push_back(f.position_of(box).y);
                        }
                    }
                    return positions;
                };
                const auto plain = trace(false);
                const auto deck = trace(true);
                for (std::size_t i = 0; i < deck.size(); ++i) {
                    REQUIRE(std::abs(deck[i] - plain[i]) <= 0.001f);
                    REQUIRE(deck[i] > 0.35f);
                }
            }
        }
    }

    TEST_CASE("one_way - crossing a tile seam or small lip retains support") {
        core::jobs::job_system jobs = {};
        for (const f32 lip : {0.0f, 0.003f, 0.01f, 0.03f}) {
            CAPTURE(lip);
            for (const f32 speed : {2.0f, 3.0f, 5.0f, 8.0f, 12.0f}) {
                CAPTURE(speed);
                const auto trace = [&](bool enabled) {
                    physics_fixture f(jobs);
                    for (i32 x = -4; x < 12; ++x) {
                        const auto tile = f.spawn_box(
                          math::vec3(static_cast<f32>(x) + 0.5f, (x < 0 ? 0.0f : lip) - 0.2f, 0.0f),
                          physics::motion_type::STATIC, math::vec3(0.5f, 0.2f, 5.0f)
                        );
                        if (enabled) {
                            auto &box = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(tile));
                            box.oneWay = physics::one_way_face::UP;
                        }
                    }
                    const f32 y = lip == 0.0f ? 1.8f : 0.5f;
                    const auto crate = f.spawn_box(math::vec3(-1.1f, y, -3.0f));
                    const auto ball = f.spawn_sphere(math::vec3(-1.05f, y, 0.0f));
                    const auto pill = f.create_at(math::vec3(-1.0f, y + 0.5f, 3.0f));
                    CONJURE_REQUIRE_OK(f.world.add<physics::capsule_collider>(pill));
                    CONJURE_REQUIRE_OK(f.world.add<physics::rigid_body>(pill));
                    std::vector<math::vec3> positions = {};
                    for (const auto actor : {crate, ball, pill}) {
                        auto &body = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(actor));
                        body.linearVelocity.x = speed;
                        body.flags |= physics::rigid_body_flags::LOCK_ROTATION;
                        const physics::physics_material material{0.0f, 0.0f};
                        CONJURE_REQUIRE_OK(f.world.add<physics::physics_material>(actor, material));
                    }
                    for (u32 step = 0; step < 60; ++step) {
                        f.run_step();
                        for (const auto actor : {crate, ball, pill}) {
                            positions.push_back(f.position_of(actor));
                        }
                    }
                    return positions;
                };
                const auto plain = trace(false);
                const auto deck = trace(true);
                for (std::size_t i = 0; i < deck.size(); ++i) {
                    REQUIRE(glm::length(deck[i] - plain[i]) <= 0.001f);
                }
            }
        }
    }

    TEST_CASE("one_way - a level and a sloping joined seam keep a named drop on the same surface") {
        core::jobs::job_system jobs = {};
        for (const f32 slope : {0.0f, 20.0f, 30.0f}) {
            for (const f32 x : {-0.2f, -0.1f, 0.0f, 0.1f, 0.2f}) {
                CAPTURE(slope);
                CAPTURE(x);
                physics_fixture f(jobs);
                const auto base = f.create_at(math::vec3(0.0f));
                physics::rigid_body fixed = {};
                fixed.motionType = physics::motion_type::KINEMATIC;
                CONJURE_REQUIRE_OK(f.world.add<physics::rigid_body>(base, fixed));
                const auto turn = glm::angleAxis(math::radians(slope), math::vec3(0.0f, 0.0f, 1.0f));
                CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::local_transform>(base)).rotation = turn;
                (void)plank(f, base, -0.5f, -0.1f);
                (void)plank(f, base, 0.5f, -0.1f);
                const auto actor = f.spawn_character(turn * math::vec3(x, 0.3f, 0.0f) - math::vec3(0.0f, 0.3f, 0.0f));
                f.run_steps(8);
                REQUIRE(f.physics.drop_through(actor, base));
                f.run_steps(45);
                CHECK(f.position_of(actor).y < -1.0f);
            }
        }
    }

    TEST_CASE("one_way - a parented character drops while its lift moves by transform") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto lift = f.spawn_following_plate(math::vec3(0.0f), math::vec3(3.0f, 0.5f, 2.0f));
        CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(lift)).oneWay = physics::one_way_face::UP;
        const auto player = f.spawn_character(math::vec3(0.0f, 0.5f, 0.0f));
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(player, scene::parent{lift}));
        f.run_steps(12);
        REQUIRE(f.physics.drop_through(player, lift));
        for (u32 i = 0; i < 60; ++i) {
            CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::local_transform>(lift)).position.x += STEP;
            f.run_step();
        }
        CHECK(f.position_of(player).y < -2.0f);
    }

    TEST_CASE("one_way - moving platform rider checks leave a loaded joined plate solid") {
        core::jobs::job_system jobs = {};
        for (const f32 height : {0.1f, 0.3f, 1.0f}) {
            CAPTURE(height);
            const auto trace = [&](bool enabled) {
                std::vector<math::vec3> path = {};
                physics_fixture f(jobs);
                const auto lift = f.create_at(math::vec3(0.0f));
                physics::rigid_body body = {};
                body.motionType = physics::motion_type::KINEMATIC;
                CONJURE_REQUIRE_OK(f.world.add<physics::rigid_body>(lift, body));
                CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(lift));
                const auto deck = plank(f, lift, 0.0f, -0.1f);
                if (!enabled) {
                    CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(deck)).oneWay
                      = physics::one_way_face::OFF;
                }
                const auto load = f.spawn_box(math::vec3(0.0f, 0.8f, 0.0f));
                f.run_steps(45);
                (void)f.spawn_box(math::vec3(0.0f, 1.5f + height, 0.0f));
                CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(lift, math::vec3(0.0f, 0.5f, 0.0f)));
                for (u32 step = 0; step < 60; ++step) {
                    f.run_step();
                    path.push_back(f.position_of(load));
                }
                CHECK(std::abs(path.back().y - 1.0f) < 0.05f);
                for (u32 step = 0; step < 10; ++step) {
                    CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::local_transform>(deck)).position.y += STEP;
                    f.run_step();
                    path.push_back(f.position_of(load));
                }
                // A piece that moves by its transform pushes the load only by going into it.
                CHECK(std::abs(path.back().y - 1.25f) < 0.06f);
                return path;
            };
            const auto plain = trace(false);
            const auto actual = trace(true);
            for (std::size_t i = 0; i < plain.size(); ++i) {
                REQUIRE(glm::length(actual[i] - plain[i]) <= 0.001f);
            }
        }
    }

    TEST_CASE("one_way - an L shaped load keeps its arm supported while the leg crosses the end") {
        core::jobs::job_system jobs = {};
        for (const bool enabled : {false, true}) {
            physics_fixture f(jobs);
            const auto deck = f.spawn_box(
              math::vec3(2.0f, -0.5f, 0.0f), physics::motion_type::STATIC, math::vec3(2.0f, 0.5f, 2.0f)
            );
            if (enabled) {
                CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(deck)).oneWay = physics::one_way_face::UP;
            }
            const auto arm = f.spawn_box(math::vec3(0.35f, 0.5f, 0.0f));
            auto &body = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(arm));
            body.flags |= physics::rigid_body_flags::LOCK_ROTATION;
            const auto leg = f.create_at(math::vec3(-0.6f, -0.8f, 0.0f));
            CONJURE_REQUIRE_OK(f.world.add<scene::parent>(leg, scene::parent{arm}));
            physics::box_collider end = {};
            end.halfExtents = math::vec3(0.2f, 0.5f, 0.2f);
            CONJURE_REQUIRE_OK(f.world.add<physics::box_collider>(leg, end));
            f.run_steps(20);
            for (u32 step = 0; step < 28; ++step) {
                CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(arm, math::vec3(0.5f, 0.0f, 0.0f)));
                f.run_step();
                REQUIRE(std::abs(f.position_of(arm).y - 0.5f) < 0.01f);
            }
            if (enabled) {
                CHECK(f.position_of(arm).x > 0.5f);
            }
        }
    }

    TEST_CASE("one_way - a dynamic deck rests on a crate but lets a rising actor through") {
        core::jobs::job_system jobs = {};
        for (const bool rising : {false, true}) {
            physics_fixture f(jobs);
            (void)f.spawn_ground();
            const auto deck = f.spawn_box(
              math::vec3(0.0f, rising ? 3.0f : 1.3f, 0.0f), physics::motion_type::DYNAMIC,
              math::vec3(3.0f, 0.25f, 2.0f)
            );
            auto &body = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(deck));
            body.gravityFactor = rising ? 0.0f : 1.0f;
            body.flags |= physics::rigid_body_flags::LOCK_ROTATION;
            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(deck)).oneWay = physics::one_way_face::UP;
            const auto box = f.spawn_box(math::vec3(1.0f, 0.5f, 0.0f));
            if (rising) {
                const auto actor = f.spawn_character(math::vec3(-1.0f, 0.0f, 0.0f));
                CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(box)).linearVelocity.y = 12.0f;
                CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::character_controller>(actor)).velocity.y = 12.0f;
                f.run_steps(35);
                CHECK(f.position_of(actor).y > 4.0f);
                CHECK(f.position_of(box).y > 4.0f);
                CHECK(std::abs(f.position_of(deck).y - 3.0f) < 0.001f);
            } else {
                f.run_steps(120);
                CHECK(std::abs(f.position_of(deck).y - 1.25f) < 0.03f);
            }
        }
    }

    TEST_CASE("one_way - a tilted crate thrown at the side travels as if the deck were absent") {
        core::jobs::job_system jobs = {};
        for (const f32 speed : {0.5f, 1.0f, 2.0f, 8.0f}) {
            for (const f32 angle : {-5.0f, -2.0f, 2.0f, 5.0f}) {
                const auto trace = [&](bool enabled) {
                    physics_fixture f(jobs);
                    if (enabled) {
                        const auto deck = f.spawn_box(
                          math::vec3(2.0f, 0.0f, 0.0f), physics::motion_type::STATIC, math::vec3(2.0f, 0.25f, 2.0f)
                        );
                        auto &surface = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(deck));
                        surface.oneWay = physics::one_way_face::UP;
                    }
                    const auto actor = f.spawn_box(math::vec3(-1.5f, 0.0f, 0.0f));
                    auto &pose = CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::local_transform>(actor));
                    pose.rotation = glm::angleAxis(math::radians(angle), math::vec3(0.0f, 0.0f, 1.0f));
                    auto &body = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(actor));
                    body.linearVelocity.x = speed;
                    body.gravityFactor = 0.0f;
                    f.run_steps(static_cast<u32>(std::lround(24.0f * 8.0f / speed)));
                    return f.position_of(actor);
                };
                CHECK(glm::length(trace(false) - trace(true)) < 0.001f);
            }
        }
    }

    TEST_CASE("one_way - simultaneous jumps ignores and drops share the same deck [parallel]") {
        for_each_job_mode([](core::jobs::job_system &jobs) {
            physics_fixture f(jobs);
            const auto deck = one_way_deck(f);
            std::vector<ecs::entity> actors = {};
            for (u32 i = 0; i < 48; ++i) {
                const auto actor = f.spawn_box(math::vec3(static_cast<f32>(i) * 2.0f - 47.0f, -2.0f, 0.0f));
                CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(actor)).linearVelocity.y = 9.0f;
                actors.push_back(actor);
            }
            f.run_steps(40);
            for (u32 i = 0; i < actors.size(); ++i) {
                REQUIRE(f.position_of(actors[i]).y > 1.0f);
                if (i % 3 == 0) {
                    REQUIRE(f.physics.ignore_collision(actors[i], deck, true));
                }
            }
            f.run_steps(145);
            for (u32 i = 0; i < actors.size(); ++i) {
                if (i % 3 == 1) {
                    REQUIRE(f.physics.drop_through(actors[i], deck));
                }
            }
            f.run_steps(60);
            for (u32 i = 0; i < actors.size(); ++i) {
                if (i % 3 == 2) {
                    CHECK(std::abs(f.position_of(actors[i]).y - 0.5f) < 0.03f);
                } else {
                    CHECK(f.position_of(actors[i]).y < -2.0f);
                }
            }
        });
    }

    TEST_CASE("one_way - a crate and character jump through and land on the same floor") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto floor = one_way_deck(f);
        const auto box = f.spawn_box(math::vec3(-2.0f, -2.0f, 0.0f));
        const auto actor = f.spawn_character(math::vec3(2.0f, -3.5f, 0.0f));
        auto &body = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(box));
        body.linearVelocity.y = 12.0f;
        auto &player = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::character_controller>(actor));
        player.velocity.y = 12.0f;
        f.run_steps(45);
        CHECK(f.position_of(box).y > 1.0f);
        CHECK(f.position_of(actor).y > 1.0f);
        f.run_steps(150);
        CHECK(std::abs(f.position_of(box).y - 0.5f) < 0.05f);
        CHECK(std::abs(f.position_of(actor).y) < 0.05f);
        CHECK(CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::character_controller>(actor)).groundEntity == floor);
    }

    TEST_CASE("one_way - dropping one sleeper or character leaves another supported and lands below") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto top = one_way_deck(f);
        const auto next = f.spawn_box(
          math::vec3(0.0f, -4.5f, 0.0f), physics::motion_type::STATIC, math::vec3(5.0f, 0.5f, 5.0f)
        );
        const auto other = f.spawn_box(math::vec3(2.0f, 1.0f, 0.0f));
        ecs::entity actor = {};
        f32 half = 0.0f;
        SUBCASE("rigid body") {
            actor = f.spawn_box(math::vec3(0.0f, 1.0f, 0.0f));
            half = 0.5f;
        }
        SUBCASE("controller") {
            actor = f.spawn_character(math::vec3(0.0f, 1.0f, 0.0f));
        }
        f.run_steps(180);
        REQUIRE(std::abs(f.position_of(actor).y - half) < 0.05f);
        if (half != 0.0f) {
            REQUIRE(f.settled(actor));
        }
        CHECK_FALSE(f.physics.drop_through(actor, next));
        REQUIRE(f.physics.drop_through(actor, top));
        f.run_steps(120);
        CHECK(std::abs(f.position_of(actor).y - (half - 4.0f)) < 0.05f);
        CHECK(std::abs(f.position_of(other).y - 0.5f) < 0.05f);
        CHECK_FALSE(f.physics.drop_through(actor, next));
        if (half == 0.0f) {
            CONJURE_REQUIRE_OK(f.physics.character_move(actor, math::vec3(0.0f, 12.0f, 0.0f)));
        } else {
            CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(actor, math::vec3(0.0f, 12.0f, 0.0f)));
        }
        f.run_steps(60);
        REQUIRE(f.position_of(actor).y > half + 1.0f);
        f.run_steps(150);
        CHECK(std::abs(f.position_of(actor).y - half) < 0.05f);
        math::transform above = {};
        above.position.y = 1.0f;
        CONJURE_REQUIRE_OK(f.physics.teleport(actor, above));
        f.run_steps(90);
        CHECK(std::abs(f.position_of(actor).y - half) < 0.05f);
    }

    TEST_CASE("one_way - reversing while still in the floor cannot catch a rising crate") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        (void)one_way_deck(f);
        const auto box = f.spawn_box(math::vec3(0.0f, -1.54f, 0.0f));
        auto &body = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(box));
        body.linearVelocity.y = 5.0f;
        body.linearDamping = 0.0f;
        body.gravityFactor = 0.0f;
        f.run_steps(24);
        const f32 height = f.position_of(box).y;
        REQUIRE(std::abs(height - 0.46f) < 0.001f);
        CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(box, math::vec3(0.0f, -4.0f, 0.0f)));
        f.run_steps(40);
        CHECK(f.position_of(box).y < -2.0f);
    }

    TEST_CASE("one_way - switching the face on a cached box takes support from a sleeping load") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto floor = f.spawn_ground();
        const auto actor = f.spawn_box(math::vec3(0.0f, 1.0f, 0.0f));
        f.run_steps(180);
        REQUIRE(f.settled(actor));
        CHECK_FALSE(f.physics.drop_through(actor, floor));
        auto &surface = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(floor));
        surface.oneWay = physics::one_way_face::DOWN;
        f.run_steps(70);
        CHECK(f.position_of(actor).y < -2.0f);
    }

    TEST_CASE("one_way - a rotated child on a moving platform drops only its own load") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto base = f.create_at(math::vec3(0.0f, -0.25f, 0.0f));
        physics::rigid_body driven = {};
        driven.motionType = physics::motion_type::KINEMATIC;
        CONJURE_REQUIRE_OK(f.world.add<physics::rigid_body>(base, driven));
        CONJURE_REQUIRE_OK(f.world.add<physics::moving_platform>(base));
        const auto left = f.create_at(math::vec3(-2.0f, 0.0f, 0.0f));
        const auto right = f.create_at(math::vec3(2.0f, 0.0f, 0.0f));
        for (const auto part : {left, right}) {
            CONJURE_REQUIRE_OK(f.world.add<scene::parent>(part, scene::parent{base}));
            physics::box_collider surface = {};
            surface.halfExtents = math::vec3(0.25f, 2.0f, 2.0f);
            surface.rotation = glm::angleAxis(math::radians(90.0f), math::vec3(0.0f, 0.0f, 1.0f));
            if (part == left) {
                surface.oneWay = physics::one_way_face::RIGHT;
            }
            CONJURE_REQUIRE_OK(f.world.add<physics::box_collider>(part, surface));
        }
        const auto box = f.spawn_box(math::vec3(-2.0f, 0.6f, 0.0f));
        const auto crate = f.spawn_box(math::vec3(2.0f, 0.6f, 0.0f));
        f.run_steps(120);
        REQUIRE(std::abs(f.position_of(box).y - 0.5f) < 0.05f);
        CHECK_FALSE(f.physics.drop_through(box, right));
        CHECK_FALSE(f.physics.drop_through(crate, base));
        REQUIRE(f.physics.drop_through(box, left));
        CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(base, math::vec3(1.0f, 0.0f, 0.0f)));
        f.run_steps(45);
        CHECK(f.position_of(box).y < -1.0f);
        CHECK(std::abs(f.position_of(box).x + 2.0f) < 0.05f);
        CHECK(std::abs(f.position_of(crate).y - 0.5f) < 0.05f);
    }

    TEST_CASE("one_way - sideways entries stay free when the nearest exit changes to the top") {
        for_each_job_mode([](core::jobs::job_system &jobs) {
            for (const f32 height : {0.5f, 0.8f}) {
                CAPTURE(height);
                physics_fixture f(jobs);
                (void)f.spawn_ground();
                const auto deck = f.spawn_box(
                  math::vec3(3.0f, height * 0.5f, 0.0f), physics::motion_type::STATIC,
                  math::vec3(3.0f, height * 0.5f, 5.0f)
                );
                CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(deck)).oneWay = physics::one_way_face::UP;
                const auto runner = f.spawn_character(math::vec3(-1.0f, 0.0f, -2.0f));
                const auto crate = f.spawn_box(math::vec3(-1.0f, 0.5f, 2.0f));
                auto &body = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(crate));
                body.linearVelocity.x = 8.0f;
                body.flags |= physics::rigid_body_flags::LOCK_ROTATION;
                for (u32 i = 0; i < 32; ++i) {
                    CONJURE_REQUIRE_OK(f.physics.character_move(runner, math::vec3(5.0f, 0.0f, 0.0f)));
                    f.run_step();
                    REQUIRE(std::abs(f.position_of(runner).y) < 0.05f);
                    REQUIRE(std::abs(f.position_of(crate).y - 0.5f) < 0.05f);
                    for (const auto &event : f.physics.contact_events()) {
                        CHECK(event.a != deck);
                        CHECK(event.b != deck);
                    }
                }
                CHECK(f.position_of(runner).x > 1.0f);
                CHECK(f.position_of(crate).x > 1.0f);
            }
        });
    }

    TEST_CASE("one_way - falling into a side and a stage sliding over a player never snap to the top") {
        for (const bool moving : {false, true}) {
            CAPTURE(moving);
            core::jobs::job_system jobs = {};
            physics_fixture f(jobs);
            (void)f.spawn_ground();
            const auto stage = f.spawn_box(
              math::vec3(4.0f, 0.4f, 0.0f), physics::motion_type::KINEMATIC, math::vec3(3.0f, 0.4f, 3.0f)
            );
            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(stage)).oneWay = physics::one_way_face::UP;
            auto &body = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(stage));
            body.linearVelocity.x = moving ? -5.0f : 0.0f;
            physics::character_controller settings = {};
            settings.velocity = moving ? math::vec3(0.0f) : math::vec3(5.0f, -0.5f, 0.0f);
            const auto actor = f.spawn_character(math::vec3(0.0f, moving ? 0.0f : 0.3f, 0.0f), settings);
            for (u32 i = 0; i < 36; ++i) {
                f.run_step();
                CHECK(f.position_of(actor).y <= 0.31f);
            }
            CHECK(std::abs(f.position_of(actor).y) < 0.03f);
            CHECK(f.position_of(actor).x > f.position_of(stage).x - 2.0f);
        }
    }

    TEST_CASE("one_way - a walk up stairs or a ramp through a deck never lifts the player") {
        for_each_job_mode([](core::jobs::job_system &jobs) {
            for (const bool stairs : {false, true}) {
                CAPTURE(stairs);
                physics_fixture f(jobs);
                const auto deck = f.spawn_box(
                  math::vec3(0.0f, 2.0f, 0.0f), physics::motion_type::STATIC, math::vec3(12.0f, 0.1f, 3.0f)
                );
                CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(deck)).oneWay = physics::one_way_face::UP;
                (void)f.spawn_ground();
                if (stairs) {
                    for (u32 i = 0; i < 12; ++i) {
                        const auto x = static_cast<f32>(i);
                        const f32 height = (x + 1.0f) * 0.25f;
                        (void)f.spawn_box(
                          math::vec3(x * 0.8f + 0.4f, height * 0.5f, 0.0f), physics::motion_type::STATIC,
                          math::vec3(0.4f, height * 0.5f, 2.0f)
                        );
                    }
                } else {
                    const auto ramp = f.spawn_box(
                      math::vec3(4.0f, 1.75f, 0.0f), physics::motion_type::STATIC, math::vec3(7.0f, 0.25f, 2.0f)
                    );
                    auto &pose = CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::local_transform>(ramp));
                    pose.rotation = glm::angleAxis(std::atan(0.5f), math::vec3(0.0f, 0.0f, 1.0f));
                }
                const auto actor = f.spawn_character(math::vec3(-1.0f, 0.0f, 0.0f));
                f.run_steps(4);
                for (u32 i = 0; i < 120; ++i) {
                    const auto before = f.position_of(actor);
                    CONJURE_REQUIRE_OK(f.physics.character_move(actor, math::vec3(5.0f, 0.0f, 0.0f)));
                    f.run_step();
                    REQUIRE(f.position_of(actor).y - before.y < (stairs ? 0.32f : 0.09f));
                    if (f.position_of(actor).y > 2.4f) {
                        break;
                    }
                }
                CHECK(f.position_of(actor).y > 2.4f);
            }
        });
    }

    TEST_CASE("one_way - a predictive contact climbs the low lip without a backward correction") {
        for (const f32 offset : {0.0f, 0.03f, 0.06f}) {
            core::jobs::job_system jobs = {};
            physics_fixture f(jobs);
            (void)f.spawn_ground();
            const auto step = f.spawn_box(
              math::vec3(3.0f, 0.1f, 0.0f), physics::motion_type::STATIC, math::vec3(3.0f, 0.1f, 2.0f)
            );
            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(step)).oneWay = physics::one_way_face::UP;
            const auto actor = f.spawn_character(math::vec3(-1.0f - offset, 0.0f, 0.0f));
            f.run_steps(4);
            for (u32 i = 0; i < 30; ++i) {
                const auto before = f.position_of(actor);
                CONJURE_REQUIRE_OK(f.physics.character_move(actor, math::vec3(5.0f, 0.0f, 0.0f)));
                f.run_step();
                CHECK(f.position_of(actor).x >= before.x - 0.005f);
            }
            CHECK(std::abs(f.position_of(actor).y - 0.2f) < 0.04f);
        }
    }

    TEST_CASE("one_way - a moving crate can stand on solid ground or another one-way crate") {
        for (const auto motion : {physics::motion_type::STATIC, physics::motion_type::KINEMATIC}) {
            core::jobs::job_system jobs = {};
            physics_fixture f(jobs);
            (void)f.spawn_box(math::vec3(0.0f, -0.5f, 0.0f), motion, math::vec3(4.0f, 0.5f, 4.0f));
            const auto bottom = f.spawn_box(math::vec3(0.0f, 0.6f, 0.0f));
            const auto top = f.spawn_box(math::vec3(0.0f, 1.8f, 0.0f));
            for (const auto piece : {bottom, top}) {
                CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(piece)).oneWay = physics::one_way_face::UP;
            }
            f.run_steps(150);
            CHECK(std::abs(f.position_of(bottom).y - 0.5f) < 0.05f);
            CHECK(std::abs(f.position_of(top).y - 1.5f) < 0.05f);
        }
    }

    TEST_CASE("one_way - walking both ways across a turned and mirrored deck never misses ground") {
        for (const bool mirror : {false, true}) {
            CAPTURE(mirror);
            core::jobs::job_system jobs = {};
            physics_fixture f(jobs);
            const auto floor = f.spawn_box(
              math::vec3(0.0f, -0.25f, 0.0f), physics::motion_type::STATIC, math::vec3(0.25f, 18.0f, 2.0f)
            );
            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(floor)).oneWay = physics::one_way_face::RIGHT;
            auto &pose = CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::local_transform>(floor));
            pose.scale.x = mirror ? -1.0f : 1.0f;
            auto &box = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(floor));
            box.rotation = glm::angleAxis(math::radians(90.0f), math::vec3(0.0f, 0.0f, 1.0f));
            const auto actor = f.spawn_character(math::vec3(0.0f));
            f.run_steps(8);
            for (const f32 speed : {5.0f, -5.0f}) {
                for (u32 i = 0; i < 120; ++i) {
                    CONJURE_REQUIRE_OK(f.physics.character_move(actor, math::vec3(speed, 0.0f, 0.0f)));
                    f.run_step();
                    const auto &player = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::character_controller>(actor));
                    REQUIRE(player.ground == physics::ground_state::ON_GROUND);
                    CHECK(player.groundEntity == floor);
                }
            }
        }
    }

    TEST_CASE("one_way - a continuous body passes a thin deck without collision events") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto deck = f.spawn_box(
          math::vec3(0.0f), physics::motion_type::STATIC, math::vec3(4.0f, 0.025f, 4.0f)
        );
        CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(deck)).oneWay = physics::one_way_face::UP;
        const auto actor = f.spawn_sphere(math::vec3(0.0f, -1.4f, 0.0f), 0.15f);
        auto &body = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(actor));
        body.flags |= physics::rigid_body_flags::CONTINUOUS_COLLISION;
        body.linearVelocity.y = 120.0f;
        f.run_steps(1);
        CHECK(f.physics.contact_events().empty());
        CHECK(f.position_of(actor).y > 0.3f);
    }

    TEST_CASE("one_way - a slow lift carries a crate up through the underside and leaves it on the deck") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto deck = f.spawn_box(
          math::vec3(0.0f, -0.1f, 0.0f), physics::motion_type::STATIC, math::vec3(8.0f, 0.1f, 2.0f)
        );
        CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(deck)).oneWay = physics::one_way_face::UP;
        const auto lift = f.spawn_box(
          math::vec3(0.0f, -1.453f, 0.0f), physics::motion_type::KINEMATIC, math::vec3(1.0f, 0.2f, 1.0f)
        );
        const auto box = f.spawn_box(math::vec3(0.0f, -0.753f, 0.0f));
        auto &load = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(box));
        load.flags |= physics::rigid_body_flags::LOCK_ROTATION;
        f.run_steps(5);
        CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(lift, math::vec3(0.0f, 0.1f, 0.0f)));
        for (u32 i = 0; i < 750; ++i) {
            f.run_step();
            REQUIRE(std::abs(f.position_of(box).y - f.position_of(lift).y - 0.7f) < 0.03f);
        }
        const f32 depth = 0.5f - f.position_of(box).y;
        CAPTURE(depth);
        REQUIRE(depth > 0.002f);
        REQUIRE(depth < 0.004f);
        CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(lift, math::vec3(0.0f)));
        f.run_steps(5);
        CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(box, math::vec3(6.0f, 0.0f, 0.0f)));
        f.run_steps(35);
        CHECK(f.position_of(box).x > 1.6f);
        CHECK(std::abs(f.position_of(box).y - 0.5f) < 0.03f);
    }

    TEST_CASE("one_way - asleep loads and distant awake actors reuse their previous pose storage") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        (void)one_way_deck(f);
        const auto resting = f.spawn_box(math::vec3(0.0f, 0.51f, 0.0f));
        for (u32 i = 0; i < 64; ++i) {
            const auto box = f.spawn_box(math::vec3(100.0f + 2.0f * static_cast<f32>(i), 3.0f, 0.0f));
            auto &body = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(box));
            body.flags = physics::rigid_body_flags::NONE;
            body.gravityFactor = 0.0f;
        }
        f.run_steps(120);
        REQUIRE(f.physics.is_sleeping(resting));
        REQUIRE(f.physics.active_body_count() == 64);
        testing::allocation_scope scope = {};
        f.run_steps(8);
        const auto allocations = scope.allocation_count();
        CHECK(allocations == 0);
        CHECK(f.physics.is_sleeping(resting));
    }

    TEST_CASE("one_way - a rising lift keeps the drop for a crate and for a character keeping upward speed") {
        core::jobs::job_system jobs = {};
        for (const f32 speed : {1.0f, 3.0f}) {
            CAPTURE(speed);
            physics_fixture f(jobs);
            const auto lift = f.spawn_box(
              math::vec3(0.0f, -0.25f, 0.0f), physics::motion_type::KINEMATIC, math::vec3(4.0f, 0.25f, 3.0f)
            );
            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(lift)).oneWay = physics::one_way_face::UP;
            const auto box = f.spawn_box(math::vec3(-1.0f, 0.5f, 0.0f));
            physics::character_controller controller = {};
            controller.whenLeavingAPlatform = physics::platform_leave::KEEP_ALL_SPEED;
            const auto player = f.spawn_character(math::vec3(1.0f, 0.0f, 0.0f), controller);
            f.run_steps(8);
            CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(lift, math::vec3(0.0f, speed, 0.0f)));
            f.run_steps(12);
            REQUIRE(f.physics.drop_through(box, lift));
            REQUIRE(f.physics.drop_through(player, lift));
            f.run_steps(60);
            CHECK(f.position_of(box).y < f.position_of(lift).y - 2.0f);
            CHECK(f.position_of(player).y < f.position_of(lift).y - 2.0f);
        }
    }

    TEST_CASE("one_way - a drop held level with a descending shelf expires") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const math::vec3 half(2.0f, 0.25f, 2.0f);
        const auto moving = physics::motion_type::KINEMATIC;
        const auto lift = f.spawn_box(math::vec3(-2.0f, -0.25f, 0.0f), moving, half);
        const auto neighbour = f.spawn_box(math::vec3(2.0f, -0.25f, 0.0f), moving, half);
        CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(lift)).oneWay = physics::one_way_face::UP;
        const auto box = f.spawn_box(math::vec3(0.0f, 0.5f, 0.0f));
        auto &load = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(box));
        load.flags |= physics::rigid_body_flags::LOCK_ROTATION;
        f.run_steps(6);
        for (const auto deck : {lift, neighbour}) {
            CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(deck, math::vec3(0.0f, -1.0f, 0.0f)));
        }
        f.run_steps(30);
        REQUIRE(f.physics.drop_through(box, lift));
        f.run_steps(45);
        CONJURE_REQUIRE_OK(f.world.destroy_entity(neighbour));
        f.run_steps(60);
        CHECK(std::abs(f.position_of(box).y - f.position_of(lift).y - 0.75f) < 0.02f);
    }

    TEST_CASE("one_way - a joined deck raised in local space catches the same falling crates") {
        core::jobs::job_system jobs = {};
        for (const f32 speed : {1.0f, 3.0f}) {
            const auto trace = [&](bool enabled) {
                physics_fixture f(jobs);
                const auto root = f.spawn_box(math::vec3(0.0f, -4.0f, 0.0f), physics::motion_type::STATIC);
                const auto deck = plank(f, root, 0.0f, 3.9f);
                auto &surface = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(deck));
                surface.halfExtents = math::vec3(8.0f, 0.1f, 2.0f);
                surface.oneWay = enabled ? physics::one_way_face::UP : physics::one_way_face::OFF;
                std::vector<ecs::entity> crates = {};
                for (u32 i = 0; i < 10; ++i) {
                    const f32 t = static_cast<f32>(i);
                    const auto crate = f.spawn_box(math::vec3(t * 1.5f - 7.0f, 0.78f + t * 0.013f, 0.0f));
                    CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(crate)).linearVelocity.y = -4.0f;
                    crates.push_back(crate);
                }
                std::vector<f32> heights = {};
                for (u32 frame = 0; frame < 14; ++frame) {
                    CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::local_transform>(deck)).position.y += speed * STEP;
                    f.run_step();
                    for (const auto crate : crates) {
                        heights.push_back(f.position_of(crate).y);
                    }
                }
                return heights;
            };
            const auto plain = trace(false);
            const auto oneWay = trace(true);
            for (usize i = 0; i < plain.size(); ++i) {
                REQUIRE(std::abs(plain[i] - oneWay[i]) <= 0.001f);
            }
        }
    }

    TEST_CASE("one_way - the second piece knows the pose before the first step") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto root = f.spawn_box(math::vec3(0.0f, -3.0f, 0.0f), physics::motion_type::STATIC);
        (void)plank(f, root, -0.5f, 2.9f);
        (void)plank(f, root, 0.5f, 2.98f);
        const auto crate = f.spawn_box(math::vec3(-0.55f, 0.5f, 0.0f));
        auto &body = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(crate));
        body.linearVelocity.x = 12.0f;
        body.flags |= physics::rigid_body_flags::LOCK_ROTATION;
        f.run_steps(3);
        CHECK(f.position_of(crate).y <= 0.501f);
        CHECK(f.position_of(crate).x > 0.02f);
    }

    TEST_CASE("one_way - a falling crate lands on ordinary loads riding a slower lift") {
        core::jobs::job_system jobs = {};
        for (const f32 rise : {1.0f, 3.0f}) {
            physics_fixture f(jobs);
            const auto lift = f.spawn_box(
              math::vec3(0.0f, -0.25f, 0.0f), physics::motion_type::KINEMATIC, math::vec3(4.0f, 0.25f, 2.0f)
            );
            const auto rider = f.spawn_box(math::vec3(0.0f, 0.5f, 0.0f));
            f.run_steps(5);
            CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(lift, math::vec3(0.0f, rise, 0.0f)));
            f.run_steps(8);
            const auto deck = f.spawn_box(f.position_of(rider) + math::vec3(0.0f, 1.4f, 0.0f));
            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(deck)).oneWay = physics::one_way_face::UP;
            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(deck)).linearVelocity.y = -4.0f;
            f.run_steps(35);
            CHECK(f.position_of(deck).y > f.position_of(rider).y + 0.95f);
        }
    }

    TEST_CASE("one_way - a grounded player supports a falling crate as with One Way Off") {
        core::jobs::job_system jobs = {};
        const auto trace = [&](bool enabled) {
            physics_fixture f(jobs);
            (void)f.spawn_ground();
            const auto player = f.spawn_character(math::vec3(0.0f));
            f.run_steps(6);
            const auto deck = f.spawn_box(
              math::vec3(0.0f, 2.8f, 0.0f), physics::motion_type::DYNAMIC, math::vec3(2.0f, 0.2f, 2.0f)
            );
            auto &body = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(deck));
            body.flags |= physics::rigid_body_flags::LOCK_ROTATION;
            body.linearVelocity.y = -4.0f;
            if (enabled) {
                CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(deck)).oneWay = physics::one_way_face::UP;
            }
            f.run_steps(32);
            return f.position_of(deck).y - f.position_of(player).y;
        };
        const auto plain = trace(false);
        REQUIRE(plain > 1.9f);
        CHECK(std::abs(plain - trace(true)) <= 0.001f);
    }

    TEST_CASE("one_way - a running character takes a low step at every stride offset") {
        core::jobs::job_system jobs = {};
        for (const f32 height : {0.15f, 0.22f, 0.24f, 0.26f, 0.30f}) {
            for (const f32 speed : {5.0f, 8.0f}) {
                const auto trace = [&](bool enabled) {
                    physics_fixture f(jobs);
                    (void)f.spawn_ground();
                    const auto step = f.spawn_box(
                      math::vec3(3.0f, 0.5f * height, 0.0f), physics::motion_type::STATIC,
                      math::vec3(3.0f, 0.5f * height, 10.0f)
                    );
                    if (enabled) {
                        auto &box = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(step));
                        box.oneWay = physics::one_way_face::UP;
                    }
                    std::vector<ecs::entity> players = {};
                    for (u32 i = 0; i < 10; ++i) {
                        const f32 k = static_cast<f32>(i);
                        players.push_back(f.spawn_character(math::vec3(-1.0f - k * speed * STEP / 10.0f, 0.0f,
                          -9.0f + k * 2.0f)));
                    }
                    f.run_steps(4);
                    std::vector<math::vec3> path = {};
                    for (u32 i = 0; i < 24; ++i) {
                        for (const auto actor : players) {
                            CONJURE_REQUIRE_OK(f.physics.character_move(actor, math::vec3(speed, 0.0f, 0.0f)));
                        }
                        f.run_step();
                        for (const auto actor : players) {
                            path.push_back(f.position_of(actor));
                        }
                    }
                    return path;
                };
                const auto plain = trace(false);
                const auto oneWay = trace(true);
                for (usize i = 0; i < plain.size(); ++i) {
                    REQUIRE(glm::length(plain[i] - oneWay[i]) <= 0.001f);
                }
            }
        }
    }

    TEST_CASE("one_way - a descending lift cannot outrun a requested drop") {
        for (const f32 speed : {0.6f, 1.0f, 2.0f, 3.0f}) {
            CAPTURE(speed);
            core::jobs::job_system jobs = {};
            physics_fixture f(jobs);
            const auto lift = f.spawn_box(
              math::vec3(0.0f, -0.2f, 0.0f), physics::motion_type::KINEMATIC, math::vec3(3.0f, 0.2f, 3.0f)
            );
            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(lift)).oneWay = physics::one_way_face::UP;
            const auto player = f.spawn_character(math::vec3(0.0f));
            f.run_steps(8);
            CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(lift, math::vec3(0.0f, -speed, 0.0f)));
            for (u32 i = 0; i < 5; ++i) {
                CONJURE_REQUIRE_OK(f.physics.character_move(player, math::vec3(0.0f)));
                f.run_step();
            }
            REQUIRE(f.physics.drop_through(player, lift));
            REQUIRE(f.physics.drop_through(player, lift));
            f.run_step();
            CHECK(CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::character_controller>(player)).groundEntity.is_null());
            f.run_steps(75);
            CHECK(f.position_of(player).y < f.position_of(lift).y - 2.0f);
        }
    }

    TEST_CASE("one_way - ignoring a wall in midair never borrows its speed") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto wall = f.spawn_box(
          math::vec3(0.0f, 0.0f, -0.5f), physics::motion_type::KINEMATIC, math::vec3(6.0f, 6.0f, 0.5f)
        );
        physics::character_controller controller = {};
        controller.whenLeavingAPlatform = physics::platform_leave::KEEP_ALL_SPEED;
        controller.velocity.z = -1.0f;
        const auto actor = f.spawn_character(math::vec3(0.0f, 0.0f, 0.32f), controller);
        f.run_step();
        CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(wall, math::vec3(4.0f, 2.0f, 0.0f)));
        f.run_step();
        CONJURE_REQUIRE_OK(f.physics.character_move(actor, math::vec3(0.0f, 0.0f, -1.0f)));
        f.run_step();
        const auto &touch = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::character_controller>(actor));
        REQUIRE(touch.groundEntity == wall);
        REQUIRE(touch.ground != physics::ground_state::ON_GROUND);
        const auto start = f.position_of(actor);
        REQUIRE(f.physics.ignore_collision(actor, wall));
        f.run_steps(3);
        const auto finish = f.position_of(actor);
        CHECK(std::abs(finish.x - start.x) < 0.001f);
        CHECK(finish.y < start.y);
    }

    TEST_CASE("one_way - an ignored carrier applies each departure policy once") {
        using policy = physics::platform_leave;
        core::jobs::job_system jobs = {};
        for (const f32 rise : {-1.0f, 1.0f}) {
            for (const auto choice : {policy::DROP_SPEED, policy::KEEP_SIDEWAYS_SPEED, policy::KEEP_ALL_SPEED,
                   policy::KEEP_ALL_BUT_DOWNWARD_SPEED}) {
                physics_fixture f(jobs);
                const auto deck = f.spawn_box(
                  math::vec3(0.0f, -0.25f, 0.0f), physics::motion_type::KINEMATIC, math::vec3(6.0f, 0.25f, 2.0f)
                );
                physics::character_controller controller = {};
                controller.whenLeavingAPlatform = choice;
                const auto actor = f.spawn_character(math::vec3(0.0f), controller);
                f.run_steps(8);
                CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(deck, math::vec3(4.0f, rise, 0.0f)));
                f.run_steps(6);
                const auto start = f.position_of(actor);
                REQUIRE(f.physics.ignore_collision(actor, deck));
                f.run_steps(2);
                const f32 x = choice == policy::DROP_SPEED ? 0.0f : 8.0f * STEP;
                CHECK(std::abs(f.position_of(actor).x - start.x - x) < 0.001f);
                const bool keep = choice == policy::KEEP_ALL_SPEED
                  || (choice == policy::KEEP_ALL_BUT_DOWNWARD_SPEED && rise > 0.0f);
                const auto &state = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::character_controller>(actor));
                CHECK(std::abs(state.velocity.y - ((keep ? rise : 0.0f) - 2.0f * GRAVITY * STEP)) < 0.001f);
            }
        }
    }

    TEST_CASE("one_way - a solid neighbour holding a drop for half a second cancels it") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto deck = f.spawn_box(
          math::vec3(2.0f, -0.5f, 0.0f), physics::motion_type::STATIC, math::vec3(2.0f, 0.5f, 2.0f)
        );
        CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(deck)).oneWay = physics::one_way_face::UP;
        const auto support = f.spawn_box(
          math::vec3(-2.0f, -0.5f, 0.0f), physics::motion_type::STATIC, math::vec3(2.0f, 0.5f, 2.0f)
        );
        const auto actor = f.spawn_box(math::vec3(0.0f, 0.5f, 0.0f));
        auto &box = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(actor));
        box.flags |= physics::rigid_body_flags::LOCK_ROTATION;
        f.run_steps(30);
        REQUIRE(f.physics.drop_through(actor, deck));
        f.run_steps(45);
        REQUIRE(std::abs(f.position_of(actor).y - 0.5f) < 0.01f);
        CONJURE_REQUIRE_OK(f.world.destroy_entity(support));
        CONJURE_REQUIRE_OK(f.physics.wake(actor));
        f.run_steps(60);
        CHECK(std::abs(f.position_of(actor).y - 0.5f) < 0.01f);
    }

    TEST_CASE("one_way - dropping keeps the chosen sideways and vertical platform velocity once") {
        using policy = physics::platform_leave;
        core::jobs::job_system jobs = {};
        for (const f32 rise : {-1.0f, 0.0f, 1.0f}) {
            for (const auto choice : {policy::DROP_SPEED, policy::KEEP_SIDEWAYS_SPEED, policy::KEEP_ALL_SPEED,
                   policy::KEEP_ALL_BUT_DOWNWARD_SPEED}) {
                CAPTURE(rise);
                CAPTURE(static_cast<int>(choice));
                physics_fixture f(jobs);
                const auto base = f.spawn_box(
                  math::vec3(0.0f, -0.25f, 0.0f), physics::motion_type::KINEMATIC, math::vec3(5.0f, 0.25f, 2.0f)
                );
                auto &box = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(base));
                box.oneWay = physics::one_way_face::UP;
                physics::character_controller controller = {};
                controller.whenLeavingAPlatform = choice;
                const auto rider = f.spawn_character(math::vec3(0.0f), controller);
                f.run_steps(8);
                CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(base, math::vec3(4.0f, rise, 0.0f)));
                f.run_steps(6);
                const auto start = f.position_of(rider);
                REQUIRE(f.physics.drop_through(rider, base));
                f.run_steps(2);
                const f32 x = choice == policy::DROP_SPEED ? 0.0f : 8.0f * STEP;
                CHECK(std::abs(f.position_of(rider).x - start.x - x) < 0.001f);
                const bool vertical = choice == policy::KEEP_ALL_SPEED
                  || (choice == policy::KEEP_ALL_BUT_DOWNWARD_SPEED && rise > 0.0f);
                const f32 expected = (vertical ? rise : 0.0f) - 2.0f * GRAVITY * STEP;
                const auto &state = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::character_controller>(rider));
                CHECK(std::abs(state.velocity.y - expected) < 0.001f);
            }
        }
    }

    TEST_CASE("one_way - a drop opens the one-way pieces underfoot across a joined seam") {
        core::jobs::job_system jobs = {};
        for (const f32 offset : {0.0f, 0.1f, 0.2f}) {
            for (u32 target = 0; target < 3; ++target) {
                CAPTURE(offset);
                CAPTURE(target);
                physics_fixture f(jobs);
                const auto owner = f.spawn_box(
                  math::vec3(0.0f, -4.5f, 0.0f), physics::motion_type::KINEMATIC, math::vec3(3.0f, 0.5f, 3.0f)
                );
                const auto left = plank(f, owner, -0.5f, 4.4f);
                const auto right = plank(f, owner, 0.5f, 4.4f);
                const auto player = f.spawn_character(math::vec3(-offset, 0.0f, 0.0f));
                f.run_steps(10);
                const auto selected = target == 0 ? owner : (target == 1 ? left : right);
                REQUIRE(f.physics.drop_through(player, selected));
                if (target == 2 || (target == 1 && offset == 0.0f)) {
                    for (u32 step = 0; step < 40; ++step) {
                        f.run_step();
                        const auto *controller = f.world.get<physics::character_controller>(player);
                        const auto &state = CONJURE_REQUIRE_NOT_NULL(controller);
                        REQUIRE(state.ground == physics::ground_state::ON_GROUND);
                        REQUIRE(std::abs(f.position_of(player).y) < 0.03f);
                    }
                    REQUIRE(f.physics.drop_through(player, owner));
                }
                f.run_steps(80);
                CHECK(std::abs(f.position_of(player).y + 4.0f) < 0.04f);
            }
        }
    }

    TEST_CASE("one_way - a crate across a seam drops only when both supports open") {
        core::jobs::job_system jobs = {};
        for (const f32 offset : {0.0f, 0.1f, 0.2f}) {
            for (u32 target = 0; target < 3; ++target) {
                CAPTURE(offset);
                CAPTURE(target);
                physics_fixture f(jobs);
                const auto owner = f.spawn_box(
                  math::vec3(0.0f, -4.5f, 0.0f), physics::motion_type::KINEMATIC, math::vec3(3.0f, 0.5f, 3.0f)
                );
                const auto left = plank(f, owner, -0.5f, 4.4f);
                const auto right = plank(f, owner, 0.5f, 4.4f);
                const auto actor = f.spawn_box(math::vec3(-offset, 0.5f, 0.0f));
                auto &body = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(actor));
                body.flags |= physics::rigid_body_flags::LOCK_ROTATION;
                f.run_steps(20);
                REQUIRE(f.physics.drop_through(actor, target == 0 ? owner : (target == 1 ? left : right)));
                f.run_steps(75);
                CHECK(std::abs(f.position_of(actor).y - (target == 0 ? -3.5f : 0.5f)) < 0.03f);
            }
        }
    }

    TEST_CASE("one_way - one child can open both its box and sphere but not the solid sibling") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto owner = f.spawn_box(
          math::vec3(0.0f, -4.5f, 0.0f), physics::motion_type::KINEMATIC, math::vec3(3.0f, 0.5f, 3.0f)
        );
        const auto part = plank(f, owner, -0.5f, 4.4f);
        physics::sphere_collider cap = {};
        cap.oneWay = physics::one_way_face::UP;
        cap.offset = math::vec3(0.6f, -0.4f, 0.0f);
        CONJURE_REQUIRE_OK(f.world.add<physics::sphere_collider>(part, cap));
        const auto player = f.spawn_character(math::vec3(0.0f));
        f.run_steps(10);
        REQUIRE(f.physics.drop_through(player, part));
        f.run_steps(90);
        CHECK(std::abs(f.position_of(player).y + 4.0f) < 0.04f);
    }

    TEST_CASE("one_way - actor teleports cancel a passage while moving the platform keeps it") {
        for (u32 route = 0; route < 4; ++route) {
            CAPTURE(route);
            core::jobs::job_system jobs = {};
            physics_fixture f(jobs);
            const auto floor = one_way_deck(f);
            const bool player = route == 2;
            const auto actor = player ? f.spawn_character(math::vec3(0.0f)) : f.spawn_box(math::vec3(0.0f, 0.5f, 0.0f));
            f.run_steps(60);
            REQUIRE(f.physics.drop_through(actor, floor));
            REQUIRE(f.physics.drop_through(actor, floor));
            f.run_steps(6);
            math::transform pose = {};
            pose.position.y = player ? 0.0f : 0.496f;
            if (route == 1) {
                CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::local_transform>(actor)).position = pose.position;
            } else if (route == 3) {
                CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::local_transform>(floor)).position.x += 0.25f;
            } else {
                CONJURE_REQUIRE_OK(f.physics.teleport(actor, pose));
            }
            f.run_steps(65);
            if (route == 3) {
                CHECK(f.position_of(actor).y < -2.0f);
            } else {
                CHECK(std::abs(f.position_of(actor).y - pose.position.y) < 0.03f);
            }
        }
    }

    TEST_CASE("one_way - animating or breaking a sibling preserves passages through the surviving leaf") {
        for (u32 route = 0; route < 3; ++route) {
            CAPTURE(route);
            core::jobs::job_system jobs = {};
            physics_fixture f(jobs);
            const auto base = f.create_at(math::vec3(0.0f, -0.1f, 0.0f));
            physics::rigid_body body = {};
            body.motionType = physics::motion_type::KINEMATIC;
            CONJURE_REQUIRE_OK(f.world.add<physics::rigid_body>(base, body));
            const auto moving = plank(f, base, 6.0f, 0.0f);
            const auto deck = plank(f, base, 0.0f, 0.0f);
            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(deck)).halfExtents.x = 3.0f;
            const auto actor = f.spawn_character(math::vec3(1.0f, 0.0f, 0.0f));
            const auto crate = f.spawn_box(math::vec3(-1.0f, 0.5f, 0.0f));
            f.run_steps(40);
            REQUIRE(f.physics.drop_through(actor, base));
            REQUIRE(f.physics.drop_through(crate, deck));
            if (route == 1) {
                CONJURE_REQUIRE_OK(f.world.destroy_entity(moving));
            } else if (route == 2) {
                CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::local_transform>(deck)).scale.x = 1.1f;
            }
            for (u32 i = 0; i < 55; ++i) {
                if (route == 0) {
                    auto &local = CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::local_transform>(moving));
                    local.rotation = glm::angleAxis(static_cast<f32>(i + 1) * 0.1f, math::vec3(0.0f, 0.0f, 1.0f));
                }
                f.run_step();
            }
            CHECK(f.position_of(actor).y < -2.0f);
            CHECK(f.position_of(crate).y < -2.0f);
        }
    }

    TEST_CASE("one_way - a natural crossing survives loss of the first child in a compound") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto base = f.create_at(math::vec3(0.0f, -0.1f, 0.0f));
        physics::rigid_body body = {};
        body.motionType = physics::motion_type::KINEMATIC;
        CONJURE_REQUIRE_OK(f.world.add<physics::rigid_body>(base, body));
        const auto first = plank(f, base, 3.0f, 0.0f);
        (void)plank(f, base, 0.0f, 0.0f);
        const auto load = f.spawn_box(math::vec3(0.0f, -0.74f, 0.0f));
        auto &crate = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(load));
        crate.gravityFactor = 0.0f;
        crate.linearVelocity.y = 4.0f;
        crate.linearDamping = 0.0f;
        f.run_steps(18);
        REQUIRE(std::abs(f.position_of(load).y - 0.46f) < 0.001f);
        CONJURE_REQUIRE_OK(f.world.destroy_entity(first));
        CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(load, math::vec3(0.0f, -4.0f, 0.0f)));
        f.run_steps(60);
        CHECK(f.position_of(load).y < -0.6f);
    }

    TEST_CASE("one_way - two colliders on one entity can have opposite faces") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto deck = f.create_at(math::vec3(0.0f));
        physics::box_collider box = {};
        box.offset.x = -2.0f;
        box.oneWay = physics::one_way_face::UP;
        physics::sphere_collider sphere = {};
        sphere.offset.x = 2.0f;
        sphere.oneWay = physics::one_way_face::DOWN;
        CONJURE_REQUIRE_OK(f.world.add<physics::box_collider>(deck, box));
        CONJURE_REQUIRE_OK(f.world.add<physics::sphere_collider>(deck, sphere));
        const auto left = f.spawn_box(math::vec3(-2.0f, 1.5f, 0.0f));
        const auto right = f.spawn_box(math::vec3(2.0f, 1.5f, 0.0f));
        f.run_steps(75);
        CHECK(std::abs(f.position_of(left).y - 1.0f) < 0.03f);
        CHECK(f.position_of(right).y < -2.0f);
    }

    TEST_CASE("one_way - triggers detect from behind without stopping the body") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto floor = one_way_deck(f);
        CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(floor)).isTrigger = true;
        const auto box = f.spawn_box(math::vec3(0.0f, -2.0f, 0.0f));
        CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(box)).linearVelocity.y = 10.0f;
        bool entered = false;
        for (u32 i = 0; i < 35; ++i) {
            f.run_step();
            for (const auto &event : f.physics.contact_events()) {
                entered |= event.kind == physics::contact_kind::TRIGGER_ENTER;
            }
        }
        CHECK(entered);
        CHECK(f.position_of(box).y > 0.5f);
    }
}
