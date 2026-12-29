// One Way against the two scenes it has to equal: the same platform with One Way off for a body that comes
// from the solid side, and no platform at all for one that comes from anywhere else. Every row of a table has
// a lane of its own in one world, and every step of its path is compared.

#include "conjure/testing/doctest.h"

#include "loaded_mesh.h"
#include "physics_test_fixture.h"

#include "conjure/core/jobs/job_system.h"
#include "conjure/core/math.h"
#include "conjure/physics/character_controller.h"
#include "conjure/physics/collision_mesh_asset.h"
#include "conjure/physics/components.h"
#include "conjure/physics/contact_events.h"
#include "conjure/scene/components.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

using namespace conjure;
using namespace physics_test;

namespace {
    enum class deck : u8 { ONE_WAY, PLAIN, ABSENT };
    enum class load : u8 { CRATE, SMALL_CRATE, BALL, CAPSULE, PLANK };

    constexpr load LOADS[] = {load::CRATE, load::SMALL_CRATE, load::BALL, load::CAPSULE};
    constexpr math::vec3 SIDE(0.0f, 0.0f, 1.0f);
    constexpr f32 LANE = 4.0f;
    constexpr f32 CLOSE = 0.001f;

    struct test_scene {
        std::vector<ecs::entity> actors = {};
        std::vector<std::string> names = {};
        std::function<void(u32)> drive = {};      // before each step

        [[nodiscard]] f32 next_lane() const {
            return LANE * static_cast<f32>(actors.size());
        }

        template <class... Words>
        void add(ecs::entity actor, const Words &...words) {
            std::ostringstream text;
            ((text << words << ' '), ...);
            actors.push_back(actor);
            names.push_back(text.str());
        }
    };

    [[nodiscard]] math::quat turned(f32 degrees) {
        return glm::angleAxis(math::radians(degrees), SIDE);
    }

    [[nodiscard]] f32 half_height(load kind) {
        constexpr f32 HEIGHTS[] = {0.5f, 0.25f, 0.3f, 1.0f, 0.1f};
        return HEIGHTS[static_cast<usize>(kind)];
    }

    // How far the lowest point of a tilted crate lies below its centre. Its corners touch as if they were round.
    [[nodiscard]] f32 reach_down(load kind, f32 degrees) {
        constexpr f32 ROUND = 0.05f;
        const f32 angle = math::radians(degrees);
        return (half_height(kind) - ROUND) * (std::abs(std::cos(angle)) + std::abs(std::sin(angle))) + ROUND;
    }

    // Nothing but contacts changes the velocity of these, so that a wrong answer shows at once.
    ecs::entity throw_load(
      physics_fixture &f, load kind, const math::vec3 &center, const math::vec3 &velocity, f32 degrees = 0.0f,
      physics::rigid_body_flags flags = physics::rigid_body_flags::NONE,
      const physics::physics_material &material = {0.0f, 0.0f}
    ) {
        ecs::entity actor = {};
        if (kind == load::BALL) {
            actor = f.spawn_sphere(center, half_height(kind));
        } else if (kind == load::CAPSULE) {
            actor = f.create_at(center);
            CONJURE_REQUIRE_OK(f.world.add<physics::rigid_body>(actor));
            CONJURE_REQUIRE_OK(f.world.add<physics::capsule_collider>(actor));
        } else {
            const f32 half = half_height(kind);
            actor = f.spawn_box(center, physics::motion_type::DYNAMIC,
              kind == load::PLANK ? math::vec3(0.8f, half, 0.4f) : math::vec3(half));
        }
        CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::local_transform>(actor)).rotation = turned(degrees);
        auto &body = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(actor));
        body.flags = flags;
        body.linearVelocity = velocity;
        body.linearDamping = 0.0f;
        body.angularDamping = 0.0f;
        CONJURE_REQUIRE_OK(f.world.add<physics::physics_material>(actor, material));
        return actor;
    }

    ecs::entity add_slab(
      physics_fixture &f, deck kind, const math::vec3 &center, const math::vec3 &half, f32 degrees = 0.0f,
      physics::motion_type motion = physics::motion_type::STATIC
    ) {
        if (kind == deck::ABSENT) {
            return {};
        }
        const auto slab = f.spawn_box(center, motion, half);
        CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::local_transform>(slab)).rotation = turned(degrees);
        if (kind == deck::ONE_WAY) {
            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(slab)).oneWay = physics::one_way_face::UP;
        }
        return slab;
    }

    // Slabs in one row, as bodies of their own or joined to one. 'top' gives the height of each.
    template <class Top>
    std::vector<ecs::entity> add_tiles(
      physics_fixture &f, deck kind, bool joined, u32 count, f32 width, const math::vec3 &start, const Top &top
    ) {
        std::vector<ecs::entity> tiles = {};
        if (kind == deck::ABSENT) {
            return tiles;
        }
        const auto root = f.create_at(math::vec3(0.0f));
        if (joined) {
            physics::rigid_body body = {};
            body.motionType = physics::motion_type::STATIC;
            CONJURE_REQUIRE_OK(f.world.add<physics::rigid_body>(root, body));
        }
        for (u32 i = 0; i < count; ++i) {
            const f32 x = (static_cast<f32>(i) + 0.5f) * width;
            const auto tile = f.create_at(start + math::vec3(x, top(i) - 0.1f, 0.0f));
            if (joined) {
                CONJURE_REQUIRE_OK(f.world.add<scene::parent>(tile, scene::parent{root}));
            }
            physics::box_collider box = {};
            box.halfExtents = math::vec3(0.5f * width, 0.1f, 1.5f);
            box.oneWay = kind == deck::ONE_WAY ? physics::one_way_face::UP : physics::one_way_face::OFF;
            CONJURE_REQUIRE_OK(f.world.add<physics::box_collider>(tile, box));
            tiles.push_back(tile);
        }
        return tiles;
    }

    void add_mesh(physics_fixture &f, deck kind, const loaded_mesh &asset, const math::vec3 &position) {
        if (kind == deck::ABSENT) {
            return;
        }
        const auto base = f.create_at(position);
        physics::mesh_collider surface = {};
        surface.mesh = asset.ref();
        surface.oneWay = kind == deck::ONE_WAY ? physics::one_way_face::UP : physics::one_way_face::OFF;
        CONJURE_REQUIRE_OK(f.world.add<physics::mesh_collider>(base, surface));
    }

    // Triangles from x = 0, three metres wide, with the solid side up.
    template <class Height>
    [[nodiscard]] physics::collision_mesh_asset sheet(u32 count, f32 cell, const Height &height) {
        std::vector<math::vec3> points = {};
        std::vector<u32> indices = {};
        const auto rows = static_cast<u32>(std::lround(3.0f / cell));
        for (u32 x = 0; x <= count; ++x) {
            for (u32 z = 0; z <= rows; ++z) {
                const f32 across = cell * static_cast<f32>(z) - 1.5f;
                const f32 along = cell * static_cast<f32>(x);
                points.emplace_back(along, height(along, across), across);
                if (x != 0 && z != 0) {
                    const u32 a = (x - 1) * (rows + 1) + z - 1;
                    indices.insert(indices.end(), {a, a + 1, a + rows + 2, a, a + rows + 2, a + rows + 1});
                }
            }
        }
        auto mesh = physics::collision_mesh_asset::from_geometry(points, indices);
        CONJURE_REQUIRE_OK(mesh);
        return std::move(mesh).value();
    }

    // Closed on all sides: x from 0 to 'length', and the height at both ends of the top.
    [[nodiscard]] physics::collision_mesh_asset closed_slab(f32 length, f32 bottom, f32 topLeft, f32 topRight) {
        const std::array<math::vec3, 8> points = {{
          {0.0f, bottom, -1.5f}, {length, bottom, -1.5f}, {0.0f, topLeft, -1.5f}, {length, topRight, -1.5f},
          {0.0f, bottom, 1.5f}, {length, bottom, 1.5f}, {0.0f, topLeft, 1.5f}, {length, topRight, 1.5f}
        }};
        const std::array<u32, 36> indices = {
          0, 2, 1, 1, 2, 3, 4, 5, 6, 5, 7, 6, 0, 1, 5, 0, 5, 4, 2, 6, 7, 2, 7, 3, 0, 4, 6, 0, 6, 2, 1, 3, 7, 1, 7, 5
        };
        auto mesh = physics::collision_mesh_asset::from_geometry(points, indices);
        CONJURE_REQUIRE_OK(mesh);
        return std::move(mesh).value();
    }

    // Once a body has tipped past an end, the platform's side is no wall for it any more.
    [[nodiscard]] bool still_above(const math::transform &pose) {
        return pose.position.y > 0.0f && (pose.rotation * math::vec3(0.0f, 1.0f, 0.0f)).y > 0.5f;
    }

    template <class Build>
    [[nodiscard]] std::vector<math::transform> travel(
      core::jobs::job_system &jobs, deck kind, u32 steps, bool gravity, const Build &build,
      std::vector<std::string> *names = nullptr, u32 collisionSteps = 1
    ) {
        auto settings = test_settings();
        settings.collisionSteps = collisionSteps;
        settings.maxCharacters = 128;
        settings.gravity.y = gravity ? -GRAVITY : 0.0f;
        physics_fixture f(jobs, settings);
        const test_scene all = build(f, kind);
        std::vector<math::transform> poses = {};
        for (u32 step = 0; step < steps; ++step) {
            if (all.drive) {
                all.drive(step);
            }
            f.run_step();
            for (const auto actor : all.actors) {
                const auto pose = f.physics.body_pose(actor);
                REQUIRE(pose.has_value());
                poses.push_back(*pose);
            }
        }
        if (names != nullptr) {
            *names = all.names;
        }
        return poses;
    }

    // A lane is compared as long as 'keeps' holds for the pose it should have.
    template <class Build, class Keeps>
    void same_paths(
      core::jobs::job_system &jobs, deck reference, u32 steps, bool gravity, const Build &build, const Keeps &keeps,
      u32 collisionSteps = 1
    ) {
        std::vector<std::string> names = {};
        const auto expected = travel(jobs, reference, steps, gravity, build, &names, collisionSteps);
        const auto actual = travel(jobs, deck::ONE_WAY, steps, gravity, build, nullptr, collisionSteps);
        REQUIRE(expected.size() == actual.size());
        REQUIRE(!names.empty());
        for (usize lane = 0; lane < names.size(); ++lane) {
            f32 distance = 0.0f;
            u32 step = 0;
            for (; step < steps && distance <= CLOSE; ++step) {
                const auto &pose = expected[step * names.size() + lane];
                if (!keeps(pose)) {
                    break;
                }
                distance = glm::length(pose.position - actual[step * names.size() + lane].position);
            }
            CHECK_MESSAGE(distance <= CLOSE, names[lane], "step ", step, " off by ", distance);
            CHECK_MESSAGE(step != 0, names[lane], "was never compared");
        }
    }

    template <class Build>
    void same_paths(core::jobs::job_system &jobs, deck reference, u32 steps, bool gravity, const Build &build) {
        same_paths(jobs, reference, steps, gravity, build, [](const math::transform &) { return true; });
    }

    // A plate on two feet, one body.
    ecs::entity spawn_table(physics_fixture &f, const math::vec3 &feet, const math::vec3 &velocity) {
        const auto table = f.spawn_box(
          feet + math::vec3(0.0f, 0.55f, 0.0f), physics::motion_type::DYNAMIC, math::vec3(0.7f, 0.05f, 0.4f)
        );
        for (const f32 x : {-0.5f, 0.5f}) {
            const auto foot = f.create_at(math::vec3(x, -0.3f, 0.0f));
            CONJURE_REQUIRE_OK(f.world.add<scene::parent>(foot, scene::parent{table}));
            physics::box_collider box = {};
            box.halfExtents = math::vec3(0.1f, 0.25f, 0.3f);
            CONJURE_REQUIRE_OK(f.world.add<physics::box_collider>(foot, box));
        }
        auto &body = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(table));
        body.flags = physics::rigid_body_flags::NONE;
        body.linearVelocity = velocity;
        body.linearDamping = 0.0f;
        return table;
    }

    // One leg, two colliders of one entity, and larger than they say.
    ecs::entity spawn_stool(physics_fixture &f, const math::vec3 &foot, const math::vec3 &velocity) {
        constexpr f32 SCALE = 1.2f;
        const auto stool = f.spawn_box(foot + math::vec3(0.0f, 0.55f * SCALE, 0.0f),
          physics::motion_type::DYNAMIC, math::vec3(0.4f, 0.05f, 0.4f));
        CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::local_transform>(stool)).scale = math::vec3(SCALE);
        physics::capsule_collider leg = {};
        leg.radius = 0.1f;
        leg.halfHeight = 0.15f;
        leg.offset.y = -0.3f;
        CONJURE_REQUIRE_OK(f.world.add<physics::capsule_collider>(stool, leg));
        auto &body = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(stool));
        body.flags = physics::rigid_body_flags::NONE;
        body.linearVelocity = velocity;
        body.linearDamping = 0.0f;
        return stool;
    }
}

TEST_SUITE("physics/one_way_paths") {

    TEST_CASE("one_way - a restored pose or a switched setting leaves a resting load where it is") {
        core::jobs::job_system jobs = {};
        same_paths(jobs, deck::PLAIN, 40, true, [](physics_fixture &f, deck kind) {
            test_scene all = {};
            std::vector<ecs::entity> switched = {};
            for (const f32 depth : {0.0f, 0.001f, 0.003f, 0.005f}) {
                for (const bool teleports : {true, false}) {
                    const f32 z = all.next_lane();
                    const auto slab = add_slab(f, kind, {0.0f, -0.5f, z}, {3.0f, 0.5f, 1.5f});
                    if (!teleports && kind == deck::ONE_WAY) {
                        switched.push_back(slab);
                    }
                    const auto crate = throw_load(f, load::CRATE, {0.0f, 0.5f - depth, z}, {});
                    all.add(crate, teleports ? "teleported from" : "switched at", depth);
                }
            }
            all.drive = [&f, switched, crates = all.actors](u32 step) {
                if (step % 5 != 4) {
                    return;
                }
                for (usize i = 0; i < crates.size(); i += 2) {
                    CONJURE_REQUIRE_OK(f.physics.teleport(crates[i], *f.physics.body_pose(crates[i])));
                }
                for (const auto slab : switched) {
                    auto &side = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(slab)).oneWay;
                    side = side == physics::one_way_face::UP ? physics::one_way_face::OFF : physics::one_way_face::UP;
                }
            };
            return all;
        });
    }

    TEST_CASE("one_way - a crate placed up to five centimetres deep is lifted and a deeper one falls") {
        core::jobs::job_system jobs = {};
        const auto build = [](std::vector<f32> depths) {
            return [depths = std::move(depths)](physics_fixture &f, deck kind) {
                test_scene all = {};
                for (const f32 depth : depths) {
                    const f32 z = all.next_lane();
                    (void)add_slab(f, kind, {0.0f, -0.5f, z}, {3.0f, 0.5f, 1.5f});
                    all.add(throw_load(f, load::CRATE, {0.0f, 0.5f - depth, z}, {}), "placed", depth, "deep");
                }
                return all;
            };
        };
        same_paths(jobs, deck::PLAIN, 60, true, build({0.01f, 0.03f, 0.05f}));
        same_paths(jobs, deck::ABSENT, 60, true, build({0.06f, 0.2f}));
    }

    TEST_CASE("one_way - switching a floor to one-way under a sleeping crate leaves it asleep and supported") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto ground = f.spawn_ground();
        const auto crate = f.spawn_box(math::vec3(0.0f, 0.5f, 0.0f));
        f.run_steps(90);
        REQUIRE(f.physics.is_sleeping(crate));
        const f32 height = f.position_of(crate).y;
        CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(ground)).oneWay = physics::one_way_face::UP;
        f.run_steps(10);
        CONJURE_REQUIRE_OK(f.physics.wake(crate));
        f.run_steps(30);
        CHECK(std::abs(f.position_of(crate).y - height) <= CLOSE);
        CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(ground)).oneWay = physics::one_way_face::DOWN;
        f.run_steps(40);
        CHECK(f.position_of(crate).y < -0.5f);
    }

    TEST_CASE("one_way - a crate slides over every lip of a floor as with One Way off") {
        core::jobs::job_system jobs = {};
        const auto build = [](bool spins) {
            return [spins](physics_fixture &f, deck kind) {
                test_scene all = {};
                for (const u32 floor : {0u, 1u, 2u}) {
                    for (const f32 lip : {0.0f, 0.003f, 0.01f, 0.03f, 0.045f}) {
                        for (const f32 speed : {0.5f, 2.0f, 5.0f, 12.0f}) {
                            const f32 z = all.next_lane();
                            const auto height = [&](u32 tile) { return tile < 4 ? 0.0f : lip; };
                            if (floor == 2) {
                                (void)add_slab(f, deck::PLAIN, {-2.0f, -0.1f, z}, {2.0f, 0.1f, 1.5f});
                                (void)add_slab(f, kind, {4.0f, lip - 0.1f, z}, {4.0f, 0.1f, 1.5f});
                            } else {
                                (void)add_tiles(f, kind, floor == 1, 12, 1.0f, {-4.0f, 0.0f, z}, height);
                            }
                            const math::vec3 center(-0.5f - 8.3f * speed * STEP, 0.5f, z);
                            all.add(throw_load(f, load::CRATE, center, {speed, 0.0f, 0.0f}, 0.0f,
                              spins ? physics::rigid_body_flags::NONE : physics::rigid_body_flags::LOCK_ROTATION),
                              floor == 0 ? "tiles" : floor == 1 ? "joined tiles" : "ordinary floor before",
                              "lip", lip, "speed", speed);
                        }
                    }
                }
                return all;
            };
        };
        for (const bool spins : {false, true}) {
            CAPTURE(spins);
            same_paths(jobs, deck::PLAIN, 50, true, build(spins),
              [](const math::transform &pose) { return pose.position.x < 7.0f; });
        }
    }

    TEST_CASE("one_way - bodies bounce over uneven tiles as with One Way off") {
        core::jobs::job_system jobs = {};
        constexpr f32 END = 14.0f;
        same_paths(jobs, deck::PLAIN, 90, true, [&](physics_fixture &f, deck kind) {
            test_scene all = {};
            for (const auto what : {load::CRATE, load::BALL}) {
                for (const f32 speed : {1.0f, 3.0f, 6.0f, 12.0f}) {
                    for (u32 seed = 0; seed < 4; ++seed) {
                        const auto height = [&](u32 tile) {
                            const u32 bits = (tile + 31u * seed + 7u) * 2654435761u;
                            return 0.04f * static_cast<f32>(bits >> 8u) / 16777216.0f;
                        };
                        const f32 z = all.next_lane();
                        (void)add_tiles(f, kind, seed % 2 == 1, 30, 0.5f, {-1.0f, 0.0f, z}, height);
                        const math::vec3 center(0.1f * static_cast<f32>(seed), half_height(what) + 0.3f, z);
                        all.add(throw_load(f, what, center, {speed, 0.0f, 0.0f}, 0.0f,
                          physics::rigid_body_flags::NONE, {0.5f, 0.3f}),
                          what == load::CRATE ? "crate" : "ball", "speed", speed, "seed", seed);
                    }
                }
            }
            return all;
        }, [](const math::transform &pose) { return pose.position.x < END - 1.0f; });
    }

    TEST_CASE("one_way - a crate leaves over the upper end of a ramp as with One Way off") {
        core::jobs::job_system jobs = {};
        same_paths(jobs, deck::PLAIN, 60, true, [](physics_fixture &f, deck kind) {
            test_scene all = {};
            for (const f32 slope : {15.0f, 25.0f, 35.0f, 45.0f}) {
                for (const f32 speed : {2.0f, 4.0f, 4.5f, 7.0f, 10.0f}) {
                    const f32 z = all.next_lane();
                    (void)add_slab(f, kind, {0.0f, 0.0f, z}, {2.0f, 0.1f, 1.5f}, slope);
                    const auto along = turned(slope);
                    all.add(throw_load(f, load::CRATE, math::vec3(0.0f, 0.0f, z) + along * math::vec3(0.5f, 0.6f, 0.0f),
                      along * math::vec3(speed, 0.0f, 0.0f), slope), "slope", slope, "speed", speed);
                }
            }
            return all;
        });
    }

    TEST_CASE("one_way - a crate goes from a ramp to a floor and back as with One Way off") {
        core::jobs::job_system jobs = {};
        same_paths(jobs, deck::PLAIN, 60, true, [](physics_fixture &f, deck kind) {
            test_scene all = {};
            for (const u32 sides : {0u, 1u, 2u, 3u}) {
                for (const f32 slope : {15.0f, 30.0f, 45.0f}) {
                    for (const f32 speed : {2.0f, 5.0f, 10.0f}) {
                        const f32 z = all.next_lane();
                        const bool down = sides == 3;
                        const math::vec3 seam(0.0f, 0.0f, z);
                        const auto ramp = turned(down ? -slope : slope);
                        (void)add_slab(f, sides == 0 ? deck::PLAIN : kind,
                          seam + ramp * math::vec3(down ? 4.0f : -4.0f, -0.1f, 0.0f), {4.0f, 0.1f, 1.5f},
                          down ? -slope : slope);
                        (void)add_slab(f, sides == 1 ? deck::PLAIN : kind,
                          seam + math::vec3(down ? -4.0f : 4.0f, -0.1f, 0.0f), {4.0f, 0.1f, 1.5f});
                        const auto along = down ? turned(0.0f) : ramp;
                        const math::vec3 start(-0.6f - 6.3f * speed * STEP, 0.5f, 0.0f);
                        all.add(throw_load(f, load::CRATE, seam + along * start,
                          along * math::vec3(speed, 0.0f, 0.0f), down ? 0.0f : slope),
                          down ? "down" : "up", "pieces", sides, "slope", slope, "speed", speed);
                    }
                }
            }
            return all;
        }, [](const math::transform &pose) { return pose.position.x < 7.0f; });
    }

    TEST_CASE("one_way - a body slides off an end and falls on one as with One Way off") {
        core::jobs::job_system jobs = {};
        same_paths(jobs, deck::PLAIN, 60, true, [](physics_fixture &f, deck kind) {
            test_scene all = {};
            for (const auto what : LOADS) {
                for (const f32 speed : {0.5f, 1.0f, 2.0f, 4.0f}) {
                    const f32 z = all.next_lane();
                    (void)add_slab(f, kind, {-3.0f, -0.25f, z}, {3.0f, 0.25f, 1.5f});
                    all.add(throw_load(f, what, {-0.1f - 0.1f * speed, half_height(what), z}, {speed, 0.0f, 0.0f},
                      0.0f, physics::rigid_body_flags::NONE, {0.3f, 0.0f}),
                      "off, body", static_cast<int>(what), "speed", speed);
                }
            }
            return all;
        }, still_above);
        same_paths(jobs, deck::PLAIN, 40, true, [](physics_fixture &f, deck kind) {
            test_scene all = {};
            for (const bool joined : {false, true}) {
                for (const auto what : {load::BALL, load::CRATE, load::CAPSULE}) {
                    for (const f32 outside : {0.0f, 0.05f, 0.1f, 0.15f, 0.2f, 0.25f}) {
                        for (const f32 speed : {0.0f, 1.0f, 3.0f, 5.0f}) {
                            const f32 z = all.next_lane();
                            if (joined) {
                                (void)add_tiles(f, kind, true, 3, 1.0f, {0.0f, 0.0f, z}, [](u32) { return 0.0f; });
                            } else {
                                (void)add_slab(f, kind, {1.5f, -0.25f, z}, {1.5f, 0.25f, 1.5f});
                            }
                            all.add(throw_load(f, what, {-outside, half_height(what) + 0.113f, z},
                              {0.0f, -speed, 0.0f}), joined ? "joined" : "box", "body", static_cast<int>(what),
                              "outside", outside, "speed", speed);
                        }
                    }
                }
            }
            return all;
        }, still_above);
    }

    TEST_CASE("one_way - a crate pushed off an end is pushed back under the platform") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        (void)add_slab(f, deck::ONE_WAY, {3.0f, -0.05f, 0.0f}, {3.0f, 0.05f, 1.5f});
        (void)add_slab(f, deck::PLAIN, {0.0f, -0.55f, 0.0f}, {6.0f, 0.1f, 1.5f});
        const auto crate = throw_load(f, load::SMALL_CRATE, {0.4f, 0.25f, 0.0f}, {});
        const auto push = [&](f32 speed, u32 steps) {
            for (u32 i = 0; i < steps; ++i) {
                const f32 fall = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(crate)).linearVelocity.y;
                CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(crate, math::vec3(speed, fall, 0.0f)));
                f.run_step();
            }
        };
        push(-1.0f, 60);
        f.run_steps(30);
        REQUIRE(f.position_of(crate).x < -0.2f);
        REQUIRE(std::abs(f.position_of(crate).y + 0.2f) < 0.01f);
        const f32 start = f.position_of(crate).x;
        push(1.0f, 90);
        CHECK(f.position_of(crate).x > start + 1.45f);
        CHECK(std::abs(f.position_of(crate).y + 0.2f) < 0.01f);
    }

    TEST_CASE("one_way - loads ride and land on moving platforms as with One Way off") {
        core::jobs::job_system jobs = {};
        // Each motion gives the height, the sideways offset, and the tilt of the platform at a time.
        using motion = std::function<math::vec3(f32)>;
        const f32 pi = math::radians(180.0f);
        const std::vector<std::pair<const char *, motion>> motions = {
          {"slow lift", [&](f32 t) { return math::vec3(0.5f * std::sin(pi * t), 0.0f, 0.0f); }},
          {"fast lift", [&](f32 t) { return math::vec3(std::sin(1.6f * pi * t), 0.0f, 0.0f); }},
          {"braking", [](f32 t) { return math::vec3(t < 1.0f ? 2.0f * t - t * t : 1.0f, 0.0f, 0.0f); }},
          {"braking downward", [](f32 t) { return math::vec3(t < 1.0f ? t * t - 2.0f * t : -1.0f, 0.0f, 0.0f); }},
          {"turning", [](f32 t) { return math::vec3(0.0f, 0.0f, math::degrees(0.5f * std::min(t, 0.6f))); }},
          {"shaking", [&](f32 t) { return math::vec3(0.0f, 0.05f * std::sin(8.0f * pi * t), 0.0f); }}
        };
        for (const bool follows : {false, true}) {
            CAPTURE(follows);
            same_paths(jobs, deck::PLAIN, 75, true, [&](physics_fixture &f, deck kind) {
                test_scene all = {};
                std::vector<ecs::entity> lifts = {};
                for (const auto &[name, path] : motions) {
                    for (const auto what : {load::CRATE, load::BALL, load::CAPSULE}) {
                        for (const f32 height : {0.0f, 0.4f, 1.3f}) {
                            const f32 z = all.next_lane();
                            const auto lift = add_slab(f, kind, {0.0f, 0.0f, z}, {4.0f, 0.25f, 1.5f}, 0.0f,
                              physics::motion_type::KINEMATIC);
                            if (follows) {
                                CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(lift)).flags =
                                  physics::rigid_body_flags::KINEMATIC_MOVES_WITH_TRANSFORM;
                            }
                            lifts.push_back(lift);
                            all.add(throw_load(f, what, {0.0f, 0.25f + half_height(what) + height, z}, {}, 0.0f,
                              physics::rigid_body_flags::NONE, {0.5f, 0.0f}),
                              name, "body", static_cast<int>(what), "from", height);
                        }
                    }
                }
                all.drive = [&f, &motions, lifts, follows](u32 step) {
                    for (usize i = 0; i < lifts.size(); ++i) {
                        const auto offset = motions[i / 9].second(static_cast<f32>(step) * STEP);
                        const math::vec3 position(offset.y, offset.x, LANE * static_cast<f32>(i));
                        if (follows) {
                            auto &pose = CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::local_transform>(lifts[i]));
                            pose.position = position;
                            pose.rotation = turned(offset.z);
                        } else {
                            math::transform pose = {};
                            pose.position = position;
                            pose.rotation = turned(offset.z);
                            CONJURE_REQUIRE_OK(f.physics.move_kinematic(lifts[i], pose));
                        }
                    }
                };
                return all;
            });
        }
    }

    TEST_CASE("one_way - a joined piece raised fast in local space catches falling crates") {
        core::jobs::job_system jobs = {};
        same_paths(jobs, deck::PLAIN, 20, true, [](physics_fixture &f, deck kind) {
            test_scene all = {};
            std::vector<std::pair<ecs::entity, f32>> raised = {};
            for (const f32 speed : {3.0f, 4.5f, 6.0f}) {
                for (u32 i = 0; i < 8; ++i) {
                    const f32 z = all.next_lane();
                    const f32 gap = 0.05f + 0.037f * static_cast<f32>(i);
                    for (const auto child : add_tiles(f, kind, true, 1, 6.0f, {-3.0f, 0.0f, z},
                           [](u32) { return 0.0f; })) {
                        raised.emplace_back(child, speed);
                    }
                    all.add(throw_load(f, load::CRATE, {0.0f, 0.5f + gap, z}, {0.0f, -4.0f, 0.0f}),
                      "raised at", speed, "gap", gap);
                }
            }
            all.drive = [&f, raised](u32 step) {
                for (const auto &[child, speed] : raised) {
                    if (step == 0) {
                        break;      // so that no crate is created inside a piece
                    }
                    CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::local_transform>(child)).position.y += speed * STEP;
                }
            };
            return all;
        });
    }

    TEST_CASE("one_way - a body that turns round inside goes back as if the platform were absent") {
        core::jobs::job_system jobs = {};
        constexpr u32 RISE = 12;
        const loaded_mesh flat(sheet(16, 0.5f, [](f32, f32) { return 0.0f; }));
        const loaded_mesh closed(closed_slab(8.0f, -0.5f, 0.0f, 0.0f));
        for (const u32 floor : {0u, 1u, 2u, 3u}) {
            CAPTURE(floor);
            same_paths(jobs, deck::ABSENT, 40, false, [&](physics_fixture &f, deck kind) {
                test_scene all = {};
                std::vector<f32> sideways = {};
                for (const f32 depth : {0.01f, 0.02f, 0.04f, 0.1f, 0.2f}) {
                    for (const f32 drift : {0.0f, 1.0f, 4.0f}) {
                        for (const f32 tilt : {0.0f, 3.0f, 30.0f}) {
                            const f32 z = all.next_lane();
                            if (floor == 0) {
                                (void)add_slab(f, kind, {0.0f, -0.1f, z}, {4.0f, 0.1f, 1.5f});
                            } else if (floor == 1) {
                                (void)add_tiles(f, kind, true, 8, 1.0f, {-4.0f, 0.0f, z}, [](u32) { return 0.0f; });
                            } else {
                                add_mesh(f, kind, floor == 2 ? flat : closed, {-4.0f, 0.0f, z});
                            }
                            const f32 start = reach_down(load::CRATE, tilt) - depth - 4.0f * STEP * RISE;
                            all.add(throw_load(f, load::CRATE, {-0.31f, start, z}, {drift, 4.0f, 0.0f}, tilt),
                              "depth", depth, "drift", drift, "tilt", tilt);
                            sideways.push_back(drift);
                        }
                    }
                }
                all.drive = [&f, actors = all.actors, sideways](u32 step) {
                    if (step == RISE) {
                        for (usize i = 0; i < actors.size(); ++i) {
                            CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(actors[i], {sideways[i], -2.0f, 0.0f}));
                        }
                    }
                };
                return all;
            });
        }
    }

    TEST_CASE("one_way - a tilted crate comes in from beside at any speed as if the platform were absent") {
        core::jobs::job_system jobs = {};
        const loaded_mesh flat(sheet(8, 0.5f, [](f32, f32) { return 0.0f; }));
        const loaded_mesh closed(closed_slab(4.0f, -0.5f, 0.0f, 0.0f));
        for (const u32 floor : {0u, 1u, 2u, 3u}) {
            CAPTURE(floor);
            same_paths(jobs, deck::ABSENT, 70, false, [&](physics_fixture &f, deck kind) {
                test_scene all = {};
                for (const f32 tilt : {-45.0f, -20.0f, -10.0f, -5.0f, -2.0f, 2.0f, 5.0f, 10.0f, 20.0f, 45.0f}) {
                    for (const f32 depth : {0.02f, 0.1f, 0.25f}) {
                        for (const f32 speed : {0.3f, 0.5f, 1.0f, 2.0f, 5.0f, 15.0f}) {
                            const f32 z = all.next_lane();
                            if (floor == 0) {
                                (void)add_slab(f, kind, {2.0f, -0.25f, z}, {2.0f, 0.25f, 1.5f});
                            } else if (floor == 1) {
                                (void)add_tiles(f, kind, true, 4, 1.0f, {0.0f, 0.0f, z}, [](u32) { return 0.0f; });
                            } else {
                                add_mesh(f, kind, floor == 2 ? flat : closed, {0.0f, 0.0f, z});
                            }
                            const f32 half = reach_down(load::CRATE, tilt);
                            all.add(throw_load(f, load::CRATE, {-half - 0.013f, half - depth, z},
                              {speed, 0.0f, 0.0f}, tilt), "tilt", tilt, "depth", depth, "speed", speed);
                        }
                    }
                }
                return all;
            });
        }
    }

    TEST_CASE("one_way - standing at the same height elsewhere does not close the next platform") {
        core::jobs::job_system jobs = {};
        same_paths(jobs, deck::ABSENT, 60, false, [](physics_fixture &f, deck kind) {
            test_scene all = {};
            for (const f32 offset : {-0.03f, -0.01f, 0.0f, 0.01f, 0.03f}) {
                const f32 z = all.next_lane();
                (void)add_slab(f, deck::ONE_WAY, {-1.0f, -0.1f, z}, {1.0f, 0.1f, 1.5f});
                (void)add_slab(f, kind, {5.0f, offset - 0.1f, z}, {2.0f, 0.1f, 1.5f});
                all.add(throw_load(f, load::SMALL_CRATE, {-1.0f, 0.249f, z}, {0.0f, -0.1f, 0.0f}), "offset", offset);
            }
            all.drive = [&f, actors = all.actors](u32 step) {
                // Over the end of the first platform, down, and up through the second.
                const math::vec3 legs[] = {{0.0f, 0.0f, 0.0f}, {0.0f, 6.0f, 0.0f}, {15.0f, 0.0f, 0.0f},
                  {0.0f, -12.0f, 0.0f}, {21.0f, 0.0f, 0.0f}, {0.0f, 9.0f, 0.0f}};
                if (step % 10 == 0) {
                    for (const auto actor : actors) {
                        CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(actor, legs[step / 10]));
                    }
                }
            };
            return all;
        });
    }

    TEST_CASE("one_way - a body is judged anew each time it leaves a platform") {
        core::jobs::job_system jobs = {};
        for (const auto what : LOADS) {
            CAPTURE(static_cast<int>(what));
            physics_fixture f(jobs);
            const auto slab = add_slab(f, deck::ONE_WAY, {0.0f, -0.1f, 0.0f}, {4.0f, 0.1f, 2.0f});
            const f32 half = half_height(what);
            const auto actor = throw_load(f, what, {0.0f, -half - 0.5f, 0.0f}, {0.0f, 8.0f, 0.0f}, 0.0f,
              physics::rigid_body_flags::LOCK_ROTATION);
            const auto rests = [&]() { return std::abs(f.position_of(actor).y - half) < 0.03f; };
            for (u32 round = 0; round < 2; ++round) {
                CAPTURE(round);
                f.run_steps(110);
                REQUIRE(rests());
                CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(actor, math::vec3(0.0f, 1.0f, 0.0f)));
                f.run_steps(40);
                REQUIRE(rests());
                REQUIRE(f.physics.drop_through(actor, slab));
                f.run_steps(45);
                const f32 below = f.position_of(actor).y;
                REQUIRE(below < -half - 0.2f);
                CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(actor, math::vec3(0.0f, 9.0f, 0.0f)));
                f.run_steps(3);
                REQUIRE(f.position_of(actor).y > below + 0.3f);
            }
        }
    }

    TEST_CASE("one_way - continuous bodies hit the solid side and pass everything else") {
        core::jobs::job_system jobs = {};
        enum class way : u8 { ABOVE, BELOW, BESIDE };
        const auto build = [](std::vector<way> ways) {
            return [ways = std::move(ways)](physics_fixture &f, deck kind) {
                test_scene all = {};
                for (const auto from : ways) {
                    for (const auto what : {load::CRATE, load::BALL, load::CAPSULE}) {
                        for (const f32 speed : {10.0f, 30.0f, 60.0f}) {
                            for (const f32 lift : {-3.0f, 0.0f, 3.0f, 6.0f}) {
                                const f32 z = all.next_lane();
                                const auto slab = add_slab(f, kind, {0.0f, -0.05f - 0.15f * lift, z},
                                  {2.0f, 0.05f, 1.5f}, 0.0f, physics::motion_type::KINEMATIC);
                                if (kind != deck::ABSENT) {
                                    CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(slab))
                                      .linearVelocity.y = lift;
                                }
                                const f32 half = half_height(what);
                                const f32 way_in = speed * 0.15f;
                                const math::vec3 center = from == way::ABOVE ? math::vec3(0.1f, half + way_in, z)
                                  : from == way::BELOW ? math::vec3(0.1f, -half - way_in - 0.3f, z)
                                  : math::vec3(-2.5f - way_in, half * 0.5f - 0.1f, z);
                                const math::vec3 velocity = from == way::ABOVE ? math::vec3(0.0f, -speed, 0.0f)
                                  : from == way::BELOW ? math::vec3(0.0f, speed, 0.0f) : math::vec3(speed, 0.0f, 0.0f);
                                all.add(throw_load(f, what, center, velocity, 0.0f,
                                  physics::rigid_body_flags::CONTINUOUS_COLLISION), "from", static_cast<int>(from),
                                  "body", static_cast<int>(what), "speed", speed, "lift", lift);
                            }
                        }
                    }
                }
                return all;
            };
        };
        same_paths(jobs, deck::PLAIN, 24, false, build({way::ABOVE}));
        same_paths(jobs, deck::ABSENT, 24, false, build({way::BELOW, way::BESIDE}));

        auto settings = test_settings();
        settings.gravity.y = 0.0f;
        physics_fixture f(jobs, settings);
        (void)build({way::BELOW, way::BESIDE})(f, deck::ONE_WAY);
        for (u32 step = 0; step < 24; ++step) {
            f.run_step();
            CHECK(f.physics.contact_events().empty());
        }
    }

    TEST_CASE("one_way - a table turns round with its feet in a deck or lands on them") {
        core::jobs::job_system jobs = {};
        const loaded_mesh thin(sheet(12, 0.5f, [](f32, f32) { return 0.0f; }));
        const auto floor = [&](physics_fixture &f, deck kind, u32 variant, f32 z) {
            if (variant == 0) {
                (void)add_slab(f, kind, {0.0f, -0.025f, z}, {3.0f, 0.025f, 1.5f});
            } else if (variant == 1) {
                add_mesh(f, kind, thin, {-3.0f, 0.0f, z});
            } else {
                (void)add_tiles(f, kind, variant == 2, 6, 1.0f, {-2.9f, 0.0f, z}, [](u32) { return 0.0f; });
            }
        };
        constexpr u32 RISE = 10;
        same_paths(jobs, deck::ABSENT, 50, false, [&](physics_fixture &f, deck kind) {
            test_scene all = {};
            for (u32 variant = 0; variant < 4; ++variant) {
                for (const f32 depth : {0.01f, 0.02f, 0.05f, 0.1f, 0.15f, 0.2f, 0.25f}) {
                    for (const bool stool : {false, true}) {
                        const f32 z = all.next_lane();
                        const math::vec3 feet(0.0f, -depth - 6.0f * STEP * RISE, z);
                        floor(f, kind, variant, z);
                        const math::vec3 up(0.0f, 6.0f, 0.0f);
                        all.add(stool ? spawn_stool(f, feet, up) : spawn_table(f, feet, up),
                          stool ? "stool on floor" : "table on floor", variant, "feet at", depth);
                    }
                }
            }
            all.drive = [&f, actors = all.actors](u32 step) {
                if (step == RISE) {
                    for (const auto actor : actors) {
                        CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(actor, math::vec3(0.0f, -2.0f, 0.0f)));
                    }
                }
            };
            return all;
        });
        physics_fixture f(jobs);
        std::vector<ecs::entity> tables = {};
        for (u32 variant = 0; variant < 4; ++variant) {
            const f32 z = LANE * static_cast<f32>(variant);
            floor(f, deck::ONE_WAY, variant, z);
            tables.push_back(spawn_table(f, {0.0f, -1.0f, z}, {0.0f, 7.0f, 0.0f}));
        }
        f.run_steps(120);
        for (const auto table : tables) {
            CHECK(f.position_of(table).y == doctest::Approx(0.55f).epsilon(0.03));
        }
    }

    TEST_CASE("one_way - round platforms bear and pass like the same shape off and absent") {
        core::jobs::job_system jobs = {};
        const auto platform = [](physics_fixture &f, deck kind, bool ball, f32 z) {
            if (kind == deck::ABSENT) {
                return;
            }
            const auto side = kind == deck::ONE_WAY ? physics::one_way_face::UP : physics::one_way_face::OFF;
            const auto base = f.create_at(math::vec3(0.0f, -0.5f, z));
            if (ball) {
                physics::sphere_collider sphere = {};
                sphere.oneWay = side;
                CONJURE_REQUIRE_OK(f.world.add<physics::sphere_collider>(base, sphere));
            } else {
                physics::capsule_collider lying = {};
                lying.halfHeight = 1.0f;
                lying.rotation = turned(90.0f);
                // The side turns with the collider.
                lying.oneWay = side == physics::one_way_face::UP ? physics::one_way_face::RIGHT : side;
                CONJURE_REQUIRE_OK(f.world.add<physics::capsule_collider>(base, lying));
            }
        };
        const auto lands = [&](physics_fixture &f, deck kind) {
            test_scene all = {};
            for (const bool ball : {true, false}) {
                for (const auto what : {load::CRATE, load::BALL, load::CAPSULE}) {
                    for (const f32 middle : {0.0f, 0.15f, 0.3f, 0.45f}) {
                        const f32 z = all.next_lane();
                        platform(f, kind, ball, z);
                        // Off the middle to the round side, which a lying capsule has along Z.
                        const math::vec3 center(ball ? middle : 0.0f, half_height(what) + 0.2f, ball ? z : z + middle);
                        all.add(throw_load(f, what, center, {0.0f, -2.0f, 0.0f}), ball ? "ball" : "capsule", "body",
                          static_cast<int>(what), "off the middle", middle);
                    }
                }
            }
            return all;
        };
        same_paths(jobs, deck::PLAIN, 25, true, lands);
        const auto passes = [&](physics_fixture &f, deck kind) {
            test_scene all = {};
            for (const bool ball : {true, false}) {
                for (const auto what : {load::CRATE, load::BALL, load::CAPSULE}) {
                    const f32 half = half_height(what);
                    for (const f32 middle : {0.0f, 0.2f, 0.45f}) {
                        const f32 z = all.next_lane();
                        platform(f, kind, ball, z);
                        all.add(throw_load(f, what, {middle, -1.3f - half, z}, {0.0f, 6.0f, 0.0f}),
                          ball ? "ball" : "capsule", "body", static_cast<int>(what), "below, off the middle", middle);
                    }
                    for (const f32 height : {-0.9f, -0.7f, -0.5f, -0.3f, -0.1f}) {
                        const f32 z = all.next_lane();
                        platform(f, kind, ball, z);
                        all.add(throw_load(f, what, {-2.5f, height, z}, {6.0f, 0.0f, 0.0f}),
                          ball ? "ball" : "capsule", "body", static_cast<int>(what), "beside at", height);
                    }
                }
            }
            return all;
        };
        same_paths(jobs, deck::ABSENT, 50, false, passes);
    }

    TEST_CASE("one_way - a one-way crate lands on a load that rides a lift as with One Way off") {
        core::jobs::job_system jobs = {};
        constexpr u32 LATE = 12;
        same_paths(jobs, deck::PLAIN, 50, true, [](physics_fixture &f, deck kind) {
            test_scene all = {};
            std::vector<std::pair<ecs::entity, f32>> late = {};
            for (const f32 speed : {-3.0f, -1.0f, 0.0f, 1.0f, 3.0f, 6.0f}) {
                for (const f32 gap : {0.0f, 0.1f, 0.5f, 1.5f}) {
                    for (const bool waits : {false, true}) {
                        const f32 z = all.next_lane();
                        const auto lift = add_slab(f, deck::PLAIN, {0.0f, -0.25f, z}, {2.0f, 0.25f, 1.5f}, 0.0f,
                          physics::motion_type::KINEMATIC);
                        if (waits) {
                            late.emplace_back(lift, speed);
                        } else {
                            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(lift)).linearVelocity.y = speed;
                        }
                        (void)throw_load(f, load::CRATE, {0.0f, 0.5f, z}, {0.0f, waits ? 0.0f : speed, 0.0f});
                        all.add(add_slab(f, kind, {0.0f, 1.5f + gap, z}, math::vec3(0.5f), 0.0f,
                          physics::motion_type::DYNAMIC), "lift", speed, "gap", gap, waits ? "late" : "");
                    }
                }
            }
            all.drive = [&f, late](u32 step) {
                if (step == LATE) {
                    for (const auto &[lift, speed] : late) {
                        CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(lift, math::vec3(0.0f, speed, 0.0f)));
                    }
                }
            };
            return all;
        });
    }

    TEST_CASE("one_way - a drop gets through a platform that moves in any way") {
        core::jobs::job_system jobs = {};
        struct motion {
            const char *name;
            f32 speed;                 // upward
            f32 acceleration = 0.0f;   // upward
            f32 turn = 0.0f;
            f32 starts = 0.0f;         // more speed in the step of the call
        };
        const motion motions[] = {
          {"still", 0.0f}, {"down 1", -1.0f}, {"down 3", -3.0f}, {"down 6", -6.0f}, {"down 8", -8.0f},
          {"up 2", 2.0f}, {"up 4", 4.0f}, {"braking", -4.0f, 2.0f}, {"faster 1", -1.0f, -1.0f},
          {"faster 3", -1.0f, -3.0f}, {"tilting", 0.0f, 0.0f, 0.5f}, {"starts", 0.0f, 0.0f, 0.0f, -6.0f}
        };
        for (const auto &row : motions) {
            INFO(std::string(row.name));
            physics_fixture f(jobs);
            const auto lift = add_slab(f, deck::ONE_WAY, {0.0f, -0.1f, 0.0f}, {8.0f, 0.1f, 3.0f}, 0.0f,
              physics::motion_type::KINEMATIC);
            physics::character_controller player = {};
            player.velocity.y = row.speed;
            const std::vector<ecs::entity> actors = {
              throw_load(f, load::CRATE, {-2.0f, 0.5f, 0.0f}, {0.0f, row.speed, 0.0f}, 0.0f, {}, {0.5f, 0.0f}),
              throw_load(f, load::BALL, {0.0f, 0.3f, 0.0f}, {0.0f, row.speed, 0.0f}, 0.0f, {}, {0.5f, 0.0f}),
              f.spawn_character(math::vec3(2.0f, 0.0f, 0.0f), player)
            };
            f32 speed = row.speed;
            const auto run = [&](u32 steps) {
                for (u32 i = 0; i < steps; ++i) {
                    speed += row.acceleration * STEP;
                    CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(lift, math::vec3(0.0f, speed, 0.0f)));
                    f.run_step();
                }
            };
            run(20);
            for (const auto actor : actors) {
                REQUIRE(f.physics.drop_through(actor, lift));
            }
            speed += row.starts;
            CONJURE_REQUIRE_OK(f.physics.set_angular_velocity(lift, math::vec3(0.0f, 0.0f, row.turn)));
            run(120);
            const auto base = f.physics.body_pose(lift);
            REQUIRE(base.has_value());
            for (const auto actor : actors) {
                const auto local = glm::inverse(base->rotation) * (f.position_of(actor) - base->position);
                CHECK_MESSAGE((local.y < -0.2f || std::abs(local.x) > 8.0f), "at ", local.x, " ", local.y);
            }
        }
    }

    TEST_CASE("one_way - a drop is granted across a hairline gap but not three centimetres above") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto deck_body = f.spawn_ground();
        CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(deck_body)).oneWay = physics::one_way_face::UP;
        const std::vector<f32> gaps = {0.001f, 0.0005f, 0.0f, -0.001f, -0.003f, -0.005f, 0.03f};
        std::vector<ecs::entity> crates = {};
        for (usize i = 0; i < gaps.size(); ++i) {
            const auto crate = throw_load(f, load::CRATE, {2.0f * static_cast<f32>(i), 0.5f + gaps[i], 0.0f}, {});
            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(crate)).gravityFactor = 0.0f;
            crates.push_back(crate);
        }
        f.run_steps(2);
        for (usize i = 0; i < gaps.size(); ++i) {
            CAPTURE(gaps[i]);
            CHECK(f.physics.drop_through(crates[i], deck_body) == (gaps[i] < 0.02f));
            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(crates[i])).gravityFactor = 1.0f;
        }
        f.run_steps(60);
        for (usize i = 0; i < gaps.size(); ++i) {
            CAPTURE(gaps[i]);
            if (gaps[i] < 0.02f) {
                CHECK(f.position_of(crates[i]).y < -1.0f);
            } else {
                CHECK(std::abs(f.position_of(crates[i]).y - 0.5f) < 0.03f);
            }
        }
    }

    TEST_CASE("one_way - a drop rests on the next shelf at any distance") {
        core::jobs::job_system jobs = {};
        for (const bool joined : {false, true}) {
            for (const bool whole : {false, true}) {
                if (whole && !joined) {
                    continue;       // a shelf of its own is the whole platform already
                }
                CAPTURE(joined);
                CAPTURE(whole);
                physics_fixture f(jobs);
                std::vector<std::pair<ecs::entity, f32>> crates = {};
                std::vector<ecs::entity> targets = {};
                for (const f32 distance : {0.2f, 0.4f, 0.7f, 1.0f, 1.3f, 1.6f}) {
                    const f32 z = LANE * static_cast<f32>(crates.size());
                    ecs::entity root = {};
                    if (joined) {
                        root = f.create_at(math::vec3(0.0f, 0.0f, z));
                        physics::rigid_body body = {};
                        body.motionType = physics::motion_type::STATIC;
                        CONJURE_REQUIRE_OK(f.world.add<physics::rigid_body>(root, body));
                    }
                    ecs::entity top = {};
                    for (const f32 height : {-distance, 0.0f}) {
                        top = f.create_at(math::vec3(0.0f, height - 0.05f, joined ? 0.0f : z));
                        if (joined) {
                            CONJURE_REQUIRE_OK(f.world.add<scene::parent>(top, scene::parent{root}));
                        }
                        physics::box_collider shelf = {};
                        shelf.halfExtents = math::vec3(2.0f, 0.05f, 1.5f);
                        shelf.oneWay = physics::one_way_face::UP;
                        CONJURE_REQUIRE_OK(f.world.add<physics::box_collider>(top, shelf));
                    }
                    targets.push_back(whole ? root : top);
                    crates.emplace_back(throw_load(f, load::CRATE, {0.0f, 0.5f, z}, {}), distance);
                }
                f.run_steps(20);
                for (usize i = 0; i < crates.size(); ++i) {
                    REQUIRE(f.physics.drop_through(crates[i].first, targets[i]));
                }
                f.run_steps(90);
                for (const auto &[crate, distance] : crates) {
                    CAPTURE(distance);
                    CHECK(std::abs(f.position_of(crate).y - (0.5f - distance)) < 0.03f);
                }
            }
        }
    }

    TEST_CASE("one_way - bodies land at the border of a closed mesh as with One Way off") {
        core::jobs::job_system jobs = {};
        const loaded_mesh closed(closed_slab(4.0f, -0.5f, 0.0f, 0.0f));
        same_paths(jobs, deck::PLAIN, 45, true, [&](physics_fixture &f, deck kind) {
            test_scene all = {};
            for (const auto what : {load::CRATE, load::PLANK, load::BALL}) {
                for (const f32 inside : {0.0f, 0.1f, 0.2f, 0.3f, 0.4f}) {
                    for (const f32 speed : {0.0f, 1.0f, 3.0f, 5.0f}) {
                        const f32 z = all.next_lane();
                        add_mesh(f, kind, closed, {0.0f, 0.0f, z});
                        all.add(throw_load(f, what, {inside, half_height(what) + 0.113f, z}, {0.0f, -speed, 0.0f}),
                          "body", static_cast<int>(what), "inside", inside, "speed", speed);
                    }
                }
            }
            return all;
        }, still_above);
    }

    TEST_CASE("one_way - bodies land and roll on a hilly mesh as with One Way off") {
        core::jobs::job_system jobs = {};
        const auto hills = [](f32 x, f32 z) { return 0.2f * std::sin(2.0f * x + 0.7f * z); };
        for (const f32 cell : {0.2f, 0.5f}) {
            CAPTURE(cell);
            const loaded_mesh land(sheet(static_cast<u32>(std::lround(16.0f / cell)), cell, hills));
            same_paths(jobs, deck::PLAIN, 90, true, [&](physics_fixture &f, deck kind) {
                test_scene all = {};
                for (const auto what : {load::CRATE, load::BALL}) {
                    for (const f32 speed : {1.0f, 3.0f, 5.0f, 8.0f}) {
                        for (const f32 offset : {0.0f, 0.3f, 0.6f}) {
                            const f32 z = all.next_lane();
                            add_mesh(f, kind, land, {0.0f, 0.0f, z});
                            all.add(throw_load(f, what, {1.5f + offset, 1.0f, z}, {speed, 0.0f, 0.0f}, 0.0f,
                              physics::rigid_body_flags::NONE, {0.4f, 0.0f}),
                              "body", static_cast<int>(what), "speed", speed, "offset", offset);
                        }
                    }
                }
                return all;
            }, [](const math::transform &pose) { return pose.position.x < 15.0f && std::abs(pose.position.y) < 1.5f; });
        }
    }

    TEST_CASE("one_way - a convex wedge bears on its slope and passes from below and from beside") {
        core::jobs::job_system jobs = {};
        const loaded_mesh shape(closed_slab(4.0f, -0.5f, 0.0f, 1.5f));
        const auto wedge = [&](physics_fixture &f, deck kind, f32 z) {
            if (kind != deck::ABSENT) {
                physics::convex_collider hull = {};
                hull.mesh = shape.ref();
                hull.oneWay = kind == deck::ONE_WAY ? physics::one_way_face::UP : physics::one_way_face::OFF;
                CONJURE_REQUIRE_OK(f.world.add<physics::convex_collider>(f.create_at({0.0f, 0.0f, z}), hull));
            }
        };
        const auto lands = [&](physics_fixture &f, deck kind) {
            test_scene all = {};
            for (const auto what : {load::CRATE, load::BALL, load::CAPSULE}) {
                for (const f32 x : {1.0f, 2.0f, 3.0f}) {
                    for (const f32 speed : {0.0f, 4.0f}) {
                        const f32 z = all.next_lane();
                        wedge(f, kind, z);
                        all.add(throw_load(f, what, {x, 0.375f * x + 1.3f * half_height(what) + 0.2f, z},
                          {speed, -2.0f, 0.0f}), "body", static_cast<int>(what), "over", x, "speed", speed);
                    }
                }
            }
            return all;
        };
        same_paths(jobs, deck::PLAIN, 25, true, lands,
          [](const math::transform &pose) { return pose.position.x > 0.6f && pose.position.x < 3.4f; });
        const auto passes = [&](physics_fixture &f, deck kind) {
            test_scene all = {};
            for (const auto what : {load::CRATE, load::BALL, load::CAPSULE}) {
                const f32 half = half_height(what);
                for (const f32 x : {1.0f, 2.0f, 3.0f}) {
                    const f32 z = all.next_lane();
                    wedge(f, kind, z);
                    all.add(throw_load(f, what, {x, -0.7f - half, z}, {0.0f, 6.0f, 0.0f}),
                      "body", static_cast<int>(what), "below", x);
                }
                for (const f32 depth : {0.1f, 0.4f, 0.9f, 1.4f}) {
                    const f32 z = all.next_lane();
                    wedge(f, kind, z);
                    all.add(throw_load(f, what, {5.0f, 1.5f - depth + half, z}, {-6.0f, 0.0f, 0.0f}),
                      "body", static_cast<int>(what), "beside", depth);
                }
            }
            return all;
        };
        // Only until the wedge has been crossed: from the high end a body comes out above the slope.
        same_paths(jobs, deck::ABSENT, 50, false, passes);
    }

    TEST_CASE("one_way - a drop gets through a fine mesh on a fast lift as one body") {
        core::jobs::job_system jobs = {};
        const loaded_mesh grid(sheet(40, 0.1f, [](f32, f32) { return 0.0f; }));
        for (const f32 speed : {3.0f, 4.0f, 6.0f}) {
            CAPTURE(speed);
            physics_fixture f(jobs);
            const auto lift = f.create_at(math::vec3(0.0f));
            physics::rigid_body body = {};
            body.motionType = physics::motion_type::KINEMATIC;
            body.linearVelocity.y = -speed;
            CONJURE_REQUIRE_OK(f.world.add<physics::rigid_body>(lift, body));
            physics::mesh_collider surface = {};
            surface.mesh = grid.ref();
            surface.oneWay = physics::one_way_face::UP;
            CONJURE_REQUIRE_OK(f.world.add<physics::mesh_collider>(lift, surface));
            const std::array actors = {
              throw_load(f, load::CRATE, {1.0f, 0.5f, 0.0f}, {0.0f, -speed, 0.0f}),
              throw_load(f, load::BALL, {3.0f, 0.3f, 0.0f}, {0.0f, -speed, 0.0f})
            };
            f.run_steps(15);
            for (const auto actor : actors) {
                REQUIRE(f.physics.drop_through(actor, lift));
            }
            f.run_steps(110);
            for (const auto actor : actors) {
                CHECK(f.position_of(actor).y < f.position_of(lift).y - 0.6f);
            }
        }
    }

    TEST_CASE("one_way - stairs and a ramp lead a player up through tiles and through a sheet") {
        core::jobs::job_system jobs = {};
        const loaded_mesh thin(sheet(40, 0.5f, [](f32, f32) { return 0.0f; }));
        for (const bool stairs : {false, true}) {
            for (const bool tiles : {false, true}) {
                CAPTURE(stairs);
                CAPTURE(tiles);
                physics_fixture f(jobs);
                (void)f.spawn_ground();
                if (tiles) {
                    (void)add_tiles(f, deck::ONE_WAY, true, 20, 1.0f, {-6.3f, 2.1f, 0.0f}, [](u32) { return 0.0f; });
                } else {
                    add_mesh(f, deck::ONE_WAY, thin, {-6.3f, 2.1f, 0.0f});
                }
                if (stairs) {
                    for (u32 i = 0; i < 12; ++i) {
                        const f32 x = static_cast<f32>(i);
                        const f32 half = (x + 1.0f) * 0.125f;
                        (void)add_slab(f, deck::PLAIN, {x * 0.8f + 0.4f, half, 0.0f}, {0.4f, half, 1.5f});
                    }
                } else {
                    (void)add_slab(f, deck::PLAIN, {4.0f, 1.75f, 0.0f}, {7.0f, 0.25f, 1.5f},
                      math::degrees(std::atan(0.5f)));
                }
                const auto player = f.spawn_character(math::vec3(-1.0f, 0.0f, 0.0f));
                f.run_steps(4);
                for (u32 i = 0; i < 120 && f.position_of(player).y <= 2.4f; ++i) {
                    const f32 before = f.position_of(player).y;
                    CONJURE_REQUIRE_OK(f.physics.character_move(player, math::vec3(5.0f, 0.0f, 0.0f)));
                    f.run_step();
                    REQUIRE(f.position_of(player).y - before < (stairs ? 0.32f : 0.09f));
                }
                CHECK(f.position_of(player).y > 2.4f);
                // Back down he comes to stand on the deck.
                for (u32 i = 0; i < 90; ++i) {
                    CONJURE_REQUIRE_OK(f.physics.character_move(player, math::vec3(-5.0f, 0.0f, 0.0f)));
                    f.run_step();
                }
                CHECK(std::abs(f.position_of(player).y - 2.1f) < 0.03f);
            }
        }
    }

    TEST_CASE("one_way - scaled and mirrored meshes and hulls keep their solid side") {
        core::jobs::job_system jobs = {};
        const loaded_mesh shape(closed_slab(4.0f, -0.5f, 0.0f, 0.5f));
        const auto scene = [&](bool lands) {
            return [&shape, lands](physics_fixture &f, deck kind) {
                test_scene all = {};
                for (const math::vec3 &scale : {math::vec3(-1.0f, 1.0f, 1.0f), math::vec3(1.0f, 1.0f, -1.0f),
                       math::vec3(1.0f, -1.0f, 1.0f), math::vec3(-1.3f, 0.7f, -1.2f)}) {
                    for (const bool hull : {false, true}) {
                        for (const auto what : LOADS) {
                            const f32 z = all.next_lane();
                            if (kind != deck::ABSENT) {
                                const auto side = kind == deck::ONE_WAY
                                  ? physics::one_way_face::UP : physics::one_way_face::OFF;
                                const auto base = f.create_at({0.0f, 0.0f, z});
                                CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::local_transform>(base)).scale = scale;
                                if (hull) {
                                    physics::convex_collider convex = {};
                                    convex.mesh = shape.ref();
                                    convex.oneWay = side;
                                    CONJURE_REQUIRE_OK(f.world.add<physics::convex_collider>(base, convex));
                                } else {
                                    physics::mesh_collider mesh = {};
                                    mesh.mesh = shape.ref();
                                    mesh.oneWay = side;
                                    CONJURE_REQUIRE_OK(f.world.add<physics::mesh_collider>(base, mesh));
                                }
                            }
                            // Over the middle of the slope, whose solid side hangs down when the height is mirrored.
                            const f32 up = scale.y > 0.0f ? 1.0f : -1.0f;
                            const f32 from = lands ? 0.25f * std::abs(scale.y) + half_height(what) + 0.3f
                              : -0.5f * std::abs(scale.y) - half_height(what) - 0.2f;
                            all.add(throw_load(f, what, {2.0f * scale.x, up * from, z},
                              {0.0f, up * (lands ? -4.0f : 6.0f), 0.0f}), "scale", scale.x, scale.y, scale.z,
                              hull ? "hull" : "mesh", "body", static_cast<int>(what));
                        }
                    }
                }
                return all;
            };
        };
        same_paths(jobs, deck::PLAIN, 25, false, scene(true));
        same_paths(jobs, deck::ABSENT, 40, false, scene(false));
    }

    TEST_CASE("one_way - a sleeping crate wakes on a moved platform as with One Way off") {
        core::jobs::job_system jobs = {};
        same_paths(jobs, deck::PLAIN, 240, true, [](physics_fixture &f, deck kind) {
            test_scene all = {};
            std::vector<std::pair<ecs::entity, math::vec3>> moved = {};
            for (const auto motion : {physics::motion_type::STATIC, physics::motion_type::KINEMATIC}) {
                for (const math::vec3 &by : {math::vec3(0.0f, -0.4f, 0.0f), math::vec3(0.0f, -0.02f, 0.0f),
                       math::vec3(0.0f, 0.02f, 0.0f), math::vec3(1.0f, 0.0f, 0.0f), math::vec3(8.0f, 0.0f, 0.0f)}) {
                    const f32 z = all.next_lane();
                    const auto slab = add_slab(f, kind, {0.0f, -0.1f, z}, {3.0f, 0.1f, 1.5f}, 0.0f, motion);
                    moved.emplace_back(slab, by);
                    const auto crate = throw_load(f, load::CRATE, {0.0f, 0.5f, z}, {}, 0.0f,
                      physics::rigid_body_flags::ALLOW_SLEEPING, {0.5f, 0.0f});
                    all.add(crate, "motion", static_cast<int>(motion), "moved by", by.x, by.y);
                }
            }
            all.drive = [&f, moved, actors = all.actors](u32 step) {
                if (step == 150) {
                    for (usize i = 0; i < moved.size(); ++i) {
                        CHECK(f.physics.is_sleeping(actors[i]));
                        CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::local_transform>(moved[i].first)).position
                          += moved[i].second;
                    }
                }
            };
            return all;
        });
    }

    TEST_CASE("one_way - a spinning table lands on its feet, its top, or its side") {
        core::jobs::job_system jobs = {};
        const loaded_mesh thin(sheet(12, 0.5f, [](f32, f32) { return 0.0f; }));
        for (const u32 variant : {0u, 1u, 2u}) {
            same_paths(jobs, deck::PLAIN, 60, true, [&](physics_fixture &f, deck kind) {
                test_scene all = {};
                for (const f32 spin : {-8.0f, -1.0f, 0.0f, 6.0f}) {
                    for (const f32 fall : {2.0f, 5.0f}) {
                        for (const f32 drift : {0.0f, 3.0f}) {
                            for (const f32 height : {0.2f, 0.6f, 1.1f}) {
                                const f32 z = all.next_lane();
                                if (variant == 0) {
                                    (void)add_slab(f, kind, {0.0f, -0.1f, z}, {3.0f, 0.1f, 1.5f});
                                } else if (variant == 1) {
                                    add_mesh(f, kind, thin, {-3.0f, 0.0f, z});
                                } else {
                                    (void)add_tiles(f, kind, true, 6, 1.0f, {-3.0f, 0.0f, z},
                                      [](u32) { return 0.0f; });
                                }
                                const auto table = spawn_table(f, {-0.5f, height + 0.3f, z}, {drift, -fall, 0.0f});
                                CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(table))
                                  .angularVelocity.z = spin;
                                all.add(table, "floor", variant, "spin", spin, "fall", fall, "drift", drift,
                                  "height", height);
                            }
                        }
                    }
                }
                return all;
            });
        }
    }

    TEST_CASE("one_way - small loads that fall fast land on a seam") {
        core::jobs::job_system jobs = {};
        const loaded_mesh coarse(sheet(12, 0.5f, [](f32, f32) { return 0.0f; }));
        const loaded_mesh fine(sheet(60, 0.1f, [](f32, f32) { return 0.0f; }));
        for (const u32 variant : {0u, 1u, 2u, 3u}) {
            same_paths(jobs, deck::PLAIN, 60, true, [&](physics_fixture &f, deck kind) {
                test_scene all = {};
                for (const bool ball : {false, true}) {
                    for (const f32 half : {0.05f, 0.1f}) {
                        for (const f32 fall : {6.0f, 12.0f}) {
                            for (const f32 drift : {0.0f, 2.0f}) {
                                for (const f32 off : {0.0f, 0.03f}) {
                                    const f32 z = all.next_lane();
                                    if (variant == 0) {
                                        add_mesh(f, kind, coarse, {-3.0f, 0.0f, z});
                                    } else if (variant == 1) {
                                        add_mesh(f, kind, fine, {-3.0f, 0.0f, z});
                                    } else {
                                        (void)add_tiles(f, kind, variant == 2, 6, 1.0f, {-3.0f, 0.0f, z},
                                          [](u32) { return 0.0f; });
                                    }
                                    const math::vec3 center(off, half + 0.31f, z);
                                    const auto actor = ball ? f.spawn_sphere(center, half)
                                      : f.spawn_box(center, physics::motion_type::DYNAMIC, math::vec3(half));
                                    auto &body = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(actor));
                                    body.flags = physics::rigid_body_flags::NONE;
                                    body.linearVelocity = {drift, -fall, 0.0f};
                                    all.add(actor, "floor", variant, ball ? "ball" : "crate", half, "fall", fall,
                                      "drift", drift, "off", off);
                                }
                            }
                        }
                    }
                }
                return all;
            });
        }
    }

    TEST_CASE("one_way - several collision steps in one update keep every path") {
        core::jobs::job_system jobs = {};
        const loaded_mesh mesh(sheet(12, 0.5f, [](f32, f32) { return 0.0f; }));
        const auto floor = [&](physics_fixture &f, deck kind, u32 variant, f32 z) {
            if (variant == 0) {
                add_mesh(f, kind, mesh, {-3.0f, 0.0f, z});
            } else if (variant == 1) {
                (void)add_tiles(f, kind, true, 6, 1.0f, {-3.0f, 0.0f, z},
                  [](u32 i) { return i % 2 == 0 ? 0.0f : 0.02f; });
            } else {
                const auto lift = add_slab(f, kind, {0.0f, -0.1f, z}, {3.0f, 0.1f, 1.5f}, 0.0f,
                  physics::motion_type::KINEMATIC);
                if (kind != deck::ABSENT) {
                    CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(lift)).linearVelocity.y = 0.5f;
                }
            }
        };
        const auto scene = [&](bool lands) {
            return [&floor, lands](physics_fixture &f, deck kind) {
                test_scene all = {};
                for (const u32 variant : {0u, 1u, 2u}) {
                    for (const auto what : LOADS) {
                        for (const f32 speed : {0.0f, 1.0f, 4.0f}) {
                            const f32 half = half_height(what);
                            const f32 z = all.next_lane();
                            floor(f, kind, variant, z);
                            all.add(throw_load(f, what, {lands ? -1.0f : -0.6f, lands ? half + 0.2f : -half - 0.4f, z},
                              {speed, lands ? -2.0f : 5.0f, 0.0f}), "floor", variant, "body", static_cast<int>(what),
                              "speed", speed);
                            if (!lands) {
                                const f32 beside = all.next_lane();
                                floor(f, kind, variant, beside);
                                all.add(throw_load(f, what, {-3.2f - 1.5f * half, 0.8f * half, beside},
                                  {speed + 0.5f, 0.0f, 0.0f}, 20.0f), "floor", variant, "body beside",
                                  static_cast<int>(what), "speed", speed);
                            }
                        }
                    }
                }
                return all;
            };
        };
        for (const u32 collisionSteps : {2u, 4u}) {
            CAPTURE(collisionSteps);
            same_paths(jobs, deck::PLAIN, 40, true, scene(true),
              [](const math::transform &pose) { return pose.position.x < 2.0f; }, collisionSteps);
            same_paths(jobs, deck::ABSENT, 30, false, scene(false),
              [](const math::transform &) { return true; }, collisionSteps);
        }
    }

    TEST_CASE("one_way - a table that sinks its narrow feet into a seam still stands on its top") {
        core::jobs::job_system jobs = {};
        for (const bool joined : {false, true}) {
            CAPTURE(joined);
            const auto build = [joined](physics_fixture &f, deck kind) {
                test_scene all = {};
                for (const f32 fall : {5.0f, 6.0f, 7.0f, 8.0f, 9.0f, 10.0f}) {
                    for (const f32 x : {-0.5f, -0.48f, -0.46f, -0.44f, -0.4f}) {
                        const f32 z = all.next_lane();
                        (void)add_tiles(f, kind, joined, 6, 1.0f, {-3.0f, 0.0f, z}, [](u32) { return 0.0f; });
                        all.add(spawn_table(f, {x, 0.9f, z}, {0.0f, -fall, 0.0f}), "fall", fall, "at", x);
                    }
                }
                return all;
            };
            constexpr u32 STEPS = 90;
            std::vector<std::string> names = {};
            const auto expected = travel(jobs, deck::PLAIN, STEPS, true, build, &names);
            const auto actual = travel(jobs, deck::ONE_WAY, STEPS, true, build);
            for (usize i = expected.size() - names.size(); i < expected.size(); ++i) {
                // Wedged between two tiles a foot is pushed both ways at once, so only the height is the same.
                CHECK_MESSAGE(std::abs(expected[i].position.y - actual[i].position.y) < 0.01f,
                  names[i % names.size()], "ends at ", actual[i].position.y, " and not ", expected[i].position.y);
                CHECK(actual[i].position.y > 0.0f);
            }
        }
    }

    TEST_CASE("one_way - bodies thrown at random land as with One Way off and rise as if there were no floor") {
        core::jobs::job_system jobs = {};
        const loaded_mesh coarse(sheet(20, 0.5f, [](f32, f32) { return 0.0f; }));
        const loaded_mesh fine(sheet(60, 0.1f, [](f32, f32) { return 0.0f; }));
        const loaded_mesh closed(closed_slab(10.0f, -0.3f, 0.0f, 0.0f));
        for (const bool falls : {true, false}) {
            CAPTURE(falls);
            const auto build = [&](physics_fixture &f, deck kind) {
                test_scene all = {};
                for (u32 seed = 0; seed < 300; ++seed) {
                    u32 state = seed * 2654435761u + 1u;
                    const auto between = [&state](f32 low, f32 high) {
                        state = state * 1664525u + 1013904223u;
                        return low + (high - low) * static_cast<f32>(state >> 8u) / 16777216.0f;
                    };
                    const auto turn = [&between](f32 most) {
                        const f32 x = between(-most, most);
                        const f32 y = between(-most, most);
                        return math::vec3(x, y, between(-most, most));
                    };
                    const f32 z = all.next_lane();
                    const u32 floor = seed % 5;
                    if (floor < 2) {
                        (void)add_tiles(f, kind, floor == 1, 10, 1.0f, {-5.0f, 0.0f, z}, [](u32) { return 0.0f; });
                    } else {
                        add_mesh(f, kind, floor == 2 ? coarse : floor == 3 ? fine : closed,
                          {floor == 3 ? -3.0f : -5.0f, 0.0f, z});
                    }
                    const f32 height = 0.95f + between(0.0f, 0.5f);
                    const math::vec3 center(between(-0.7f, 0.7f), falls ? height : -0.5f - height, z);
                    const f32 rise = falls ? between(-9.0f, 1.0f) : between(2.0f, 9.0f);
                    const math::vec3 velocity(between(-4.0f, 4.0f), rise, between(-0.4f, 0.4f));
                    // Every sixth is a table, every other sixth a stool.
                    const u32 kindOfBody = seed / 5 % 6;
                    ecs::entity actor = {};
                    if (kindOfBody == 4) {
                        actor = spawn_table(f, center - math::vec3(0.0f, 0.55f, 0.0f), velocity);
                    } else if (kindOfBody == 5) {
                        actor = spawn_stool(f, center - math::vec3(0.0f, 0.66f, 0.0f), velocity);
                    } else {
                        actor = throw_load(f, LOADS[kindOfBody], center, velocity);
                    }
                    CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::local_transform>(actor)).rotation
                      = math::quat(turn(math::radians(180.0f)));
                    CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(actor)).angularVelocity
                      = seed % 2 == 0 ? math::vec3(0.0f) : turn(6.0f);
                    all.add(actor, "seed", seed, "floor", floor, "body", kindOfBody);
                }
                return all;
            };
            same_paths(jobs, falls ? deck::PLAIN : deck::ABSENT, falls ? 90 : 40, true, build,
              [falls](const math::transform &pose) {
                  // One that fell past the edge meets the next lane's floor, and one that came through may land.
                  return falls ? pose.position.y > 0.0f : pose.position.y < -0.05f;
              });
        }
    }

    TEST_CASE("one_way - players walk, jump, and land as with One Way off and rise as if there were no floor") {
        core::jobs::job_system jobs = {};
        const loaded_mesh fine(sheet(80, 0.1f, [](f32, f32) { return 0.0f; }));
        const loaded_mesh closed(closed_slab(20.0f, -0.3f, 0.0f, 0.0f));
        const loaded_mesh hills(sheet(80, 0.25f, [](f32 x, f32 z) {
            return 0.25f * std::sin(1.3f * x) * std::cos(0.9f * z);
        }));
        struct walker {
            ecs::entity actor = {};
            math::vec3 walk = {};
            f32 jump = 0.0f;
            u32 jumpsEvery = 0;
            u32 turnsEvery = 0;
        };
        for (const bool falls : {true, false}) {
            CAPTURE(falls);
            same_paths(jobs, falls ? deck::PLAIN : deck::ABSENT, 90, true, [&](physics_fixture &f, deck kind) {
                test_scene all = {};
                std::vector<walker> walkers = {};
                for (u32 seed = 0; seed < 100; ++seed) {
                    u32 state = seed * 2654435761u + 1u;
                    const auto between = [&state](f32 low, f32 high) {
                        state = state * 1664525u + 1013904223u;
                        return low + (high - low) * static_cast<f32>(state >> 8u) / 16777216.0f;
                    };
                    const f32 z = all.next_lane();
                    const u32 floor = seed % 5;
                    if (floor < 2) {
                        (void)add_tiles(f, kind, floor == 1, 20, 1.0f, {-10.0f, 0.0f, z}, [](u32) { return 0.0f; });
                    } else {
                        add_mesh(f, kind, floor == 2 ? fine : floor == 3 ? closed : hills,
                          {floor == 2 ? -4.0f : -10.0f, 0.0f, z});
                    }
                    const f32 height = falls ? 0.3f + between(0.0f, 0.9f) : -2.1f - between(0.0f, 0.4f);
                    walker next = {};
                    next.actor = f.spawn_character({between(-2.0f, 2.0f), height, z});
                    next.walk = {between(-6.0f, 6.0f), 0.0f, 0.0f};
                    next.jump = between(3.0f, 7.0f);
                    next.jumpsEvery = 5 + static_cast<u32>(between(0.0f, 35.0f));
                    next.turnsEvery = 10 + static_cast<u32>(between(0.0f, 15.0f));
                    CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::character_controller>(next.actor)).velocity.y
                      = falls ? 0.0f : between(3.0f, 9.5f);
                    walkers.push_back(next);
                    all.add(next.actor, "seed", seed, "floor", floor);
                }
                all.drive = [&f, walkers, falls](u32 step) {
                    for (const auto &value : walkers) {
                        auto &velocity
                          = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::character_controller>(value.actor)).velocity;
                        const f32 side = (step / value.turnsEvery) % 2 == 0 ? 1.0f : -1.0f;
                        const bool jumps = falls && step % value.jumpsEvery == value.jumpsEvery - 1;
                        velocity = {side * value.walk.x, jumps ? value.jump : velocity.y, 0.0f};
                    }
                };
                return all;
            }, [falls](const math::transform &pose) { return falls || pose.position.y < -0.3f; });
        }
    }

    TEST_CASE("one_way - a load tips over a corner as with One Way off") {
        core::jobs::job_system jobs = {};
        for (const u32 collisionSteps : {1u, 2u, 4u}) {
            CAPTURE(collisionSteps);
            same_paths(jobs, deck::PLAIN, 45, true, [](physics_fixture &f, deck kind) {
                test_scene all = {};
                for (const auto what : LOADS) {
                    for (const f32 yaw : {0.0f, 30.0f, 45.0f}) {
                        for (const auto &[x, z] : std::array<std::pair<f32, f32>, 5>{{
                               {0.1f, 0.0f}, {0.2f, 0.0f}, {0.1f, 0.1f}, {0.2f, 0.1f}, {0.2f, 0.2f}
                             }}) {
                            for (const f32 speed : {0.0f, 4.0f}) {
                                const auto turn = glm::angleAxis(math::radians(yaw), math::vec3(0.0f, 1.0f, 0.0f));
                                const math::vec3 middle(1.0f, 0.0f, all.next_lane());
                                const auto slab = add_slab(f, kind, middle - math::vec3(0.0f, 0.25f, 0.0f),
                                  {1.0f, 0.25f, 1.0f});
                                CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::local_transform>(slab)).rotation = turn;
                                const f32 size = half_height(what);
                                const auto corner = middle + turn * math::vec3(-1.0f, 0.0f, -1.0f);
                                all.add(throw_load(f, what,
                                  corner + math::vec3(-2.0f * x * size, size + 0.113f, -2.0f * z * size),
                                  {0.0f, -speed, 0.0f}), "load", static_cast<int>(what), "turned by", yaw, "past by",
                                  x, z, "falls at", speed);
                            }
                        }
                    }
                }
                return all;
            }, still_above, collisionSteps);
        }
    }

    TEST_CASE("one_way - a floor far below ends what a crate remembers of its platform") {
        core::jobs::job_system jobs = {};
        for (const f32 under : {0.01f, 0.03f, 0.045f}) {
            CAPTURE(under);
            // Alone in its world. Among many platforms every floor is remembered.
            same_paths(jobs, deck::ABSENT, 100, false, [&](physics_fixture &f, deck kind) {
                test_scene all = {};
                (void)add_slab(f, kind, {0.0f, -0.05f, 0.0f}, {1.0f, 0.05f, 1.5f});
                (void)add_slab(f, deck::PLAIN, {0.0f, -4.5f, 0.0f}, {8.0f, 0.5f, 1.5f});
                const auto crate = throw_load(f, load::SMALL_CRATE, {0.9f, 0.25f, 0.0f}, {});
                all.add(crate, "comes back", under, "under the top");
                all.drive = [&f, crate, under](u32 step) {
                    // It rests on the platform, leaves it, rests on the floor, and comes in from beside.
                    const math::vec3 velocity = step < 5 ? math::vec3(0.0f)
                      : step < 35 ? math::vec3(3.0f, 0.0f, 0.0f)
                      : step < 55 ? math::vec3(0.0f, -12.0f, 0.0f)
                      : step < 60 ? math::vec3(0.0f, -0.1f, 0.0f)
                      : step < 70 ? math::vec3(0.0f, (4.0f - under) * 6.0f, 0.0f)
                      : math::vec3(-3.0f, 0.0f, 0.0f);
                    CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(crate, velocity));
                };
                return all;
            });
        }
    }

    TEST_CASE("one_way - a lift takes a thin plate up through a thin platform") {
        core::jobs::job_system jobs = {};
        same_paths(jobs, deck::ABSENT, 120, true, [](physics_fixture &f, deck kind) {
            test_scene all = {};
            for (const f32 half : {0.01f, 0.015f, 0.03f}) {
                for (const f32 speed : {0.3f, 1.0f, 3.0f}) {
                    const f32 z = all.next_lane();
                    const f32 start = -0.2f - 0.3f * speed;
                    (void)add_slab(f, kind, {0.0f, -0.005f, z}, {3.0f, 0.005f, 1.5f});
                    const auto lift = add_slab(f, deck::PLAIN, {0.0f, start - 0.1f, z}, {1.0f, 0.1f, 1.0f}, 0.0f,
                      physics::motion_type::KINEMATIC);
                    CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(lift)).linearVelocity.y = speed;
                    const auto plate = f.spawn_box({0.0f, start + half, z}, physics::motion_type::DYNAMIC,
                      {0.5f, half, 0.5f});
                    auto &body = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(plate));
                    body.linearVelocity.y = speed;
                    body.flags = physics::rigid_body_flags::NONE;
                    all.add(plate, "half", half, "thick, up at", speed);
                }
            }
            return all;
        });
    }

    TEST_CASE("one_way - a platform that grows or shrinks takes its load along as with One Way off") {
        core::jobs::job_system jobs = {};
        same_paths(jobs, deck::PLAIN, 60, true, [](physics_fixture &f, deck kind) {
            test_scene all = {};
            std::vector<std::pair<ecs::entity, f32>> slabs = {};
            for (const auto what : {load::CRATE, load::BALL}) {
                for (const f32 rate : {-0.3f, 0.3f, 1.0f, 3.0f}) {
                    const f32 z = all.next_lane();
                    slabs.emplace_back(add_slab(f, kind, {0.0f, -0.25f, z}, {3.0f, 0.25f, 1.5f}), rate);
                    all.add(throw_load(f, what, {0.0f, half_height(what), z}, {}),
                      "load", static_cast<int>(what), "grows by", rate, "each second");
                }
            }
            all.drive = [&f, slabs](u32 step) {
                for (usize i = 0; step >= 10 && step < 40 && i < slabs.size(); ++i) {
                    const auto &[slab, rate] = slabs[i];
                    CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::local_transform>(slab)).scale.y *= 1.0f + rate * STEP;
                }
            };
            return all;
        });
    }

    TEST_CASE("one_way - one-way crates rest on lifts, on their sides, and in towers as with One Way off") {
        core::jobs::job_system jobs = {};
        same_paths(jobs, deck::PLAIN, 100, true, [](physics_fixture &f, deck kind) {
            test_scene all = {};
            const auto add = [&](load what, const math::vec3 &at, f32 turn) {
                const auto crate = throw_load(f, what, at, {}, turn, physics::rigid_body_flags::NONE, {0.4f, 0.0f});
                CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(crate)).oneWay
                  = kind == deck::ONE_WAY ? physics::one_way_face::UP : physics::one_way_face::OFF;
                return crate;
            };
            const auto add_lift = [&](f32 z, f32 speed) {
                const auto lift = add_slab(f, deck::PLAIN, {0.0f, -0.5f, z}, {2.0f, 0.5f, 1.5f}, 0.0f,
                  physics::motion_type::KINEMATIC);
                CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(lift)).linearVelocity.y = speed;
            };
            for (const f32 speed : {-2.0f, 0.0f, 0.5f, 3.0f}) {
                for (const f32 turn : {0.0f, 40.0f, 90.0f, 180.0f}) {
                    for (const f32 height : {0.0f, 0.5f}) {
                        const f32 z = all.next_lane();
                        add_lift(z, speed);
                        all.add(add(load::CRATE, {0.0f, reach_down(load::CRATE, turn) + height, z}, turn),
                          "lift at", speed, "turned by", turn, "from", height);
                    }
                }
                const f32 z = all.next_lane();
                add_lift(z, speed);
                for (u32 i = 0; i < 4; ++i) {
                    const auto count = static_cast<f32>(i);
                    all.add(add(load::SMALL_CRATE, {0.05f * static_cast<f32>(i % 2), 0.25f + 0.52f * count, z}, 0.0f),
                      "lift at", speed, "crate", i, "of a tower");
                }
            }
            return all;
        });
    }

    TEST_CASE("one_way - a crate turns round under a loose one-way deck without touching it") {
        core::jobs::job_system jobs = {};
        same_paths(jobs, deck::ABSENT, 60, false, [](physics_fixture &f, deck kind) {
            test_scene all = {};
            constexpr f32 SPEED = 3.0f;
            for (const f32 inside : {0.06f, 0.08f, 0.15f, 0.3f}) {
                for (const auto what : LOADS) {
                    const f32 z = all.next_lane();
                    if (kind != deck::ABSENT) {
                        (void)add_slab(f, kind, {0.0f, 0.5f, z}, {1.5f, 0.5f, 1.5f}, 0.0f,
                          physics::motion_type::DYNAMIC);
                    }
                    all.add(throw_load(f, what, {0.0f, inside - half_height(what) - 10.0f * SPEED * STEP, z},
                      {0.0f, SPEED, 0.0f}), "load", static_cast<int>(what), "inside by", inside);
                }
            }
            all.drive = [&f, actors = all.actors](u32 step) {
                for (usize i = 0; step == 10 && i < actors.size(); ++i) {
                    CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(actors[i], {0.0f, -0.1f * SPEED, 0.0f}));
                }
            };
            return all;
        });
    }

    TEST_CASE("one_way - a one-way crate lands on a crate that rises more slowly than it falls") {
        core::jobs::job_system jobs = {};
        same_paths(jobs, deck::PLAIN, 90, true, [](physics_fixture &f, deck kind) {
            test_scene all = {};
            const auto one_way = [&](ecs::entity crate) {
                CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(crate)).oneWay
                  = kind == deck::ONE_WAY ? physics::one_way_face::UP : physics::one_way_face::OFF;
            };
            for (const f32 up : {1.0f, 2.0f, 4.0f}) {
                for (const f32 gap : {0.1f, 0.4f}) {
                    const f32 z = all.next_lane();
                    const auto below = throw_load(f, load::CRATE, {0.0f, 0.0f, z}, {0.0f, up, 0.0f});
                    const auto above = throw_load(f, load::CRATE, {0.0f, 1.0f + gap, z}, {0.0f, -5.0f, 0.0f});
                    one_way(above);
                    all.add(above, "falls on a crate that rises at", up, "gap", gap);
                    all.add(below, "is that crate");
                }
            }
            return all;
        });
    }

    TEST_CASE("one_way - a one-way crate stays on the head of a player whom a lift takes up") {
        core::jobs::job_system jobs = {};
        const auto build = [](physics_fixture &f, deck kind) {
            test_scene all = {};
            for (const f32 up : {0.5f, 1.0f, 2.0f, 3.0f, 4.0f}) {
                for (const f32 gap : {0.1f, 0.5f, 1.0f}) {
                    const f32 z = all.next_lane();
                    const auto lift = add_slab(f, deck::PLAIN, {0.0f, -0.5f, z}, {2.0f, 0.5f, 1.5f}, 0.0f,
                      physics::motion_type::KINEMATIC);
                    CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(lift)).linearVelocity.y = up;
                    all.add(f.spawn_character({0.0f, 0.0f, z}), "player taken up at", up, "gap", gap);
                    const auto crate = f.spawn_box({0.0f, 1.9f + gap, z}, physics::motion_type::DYNAMIC,
                      {0.8f, 0.1f, 0.8f});
                    CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(crate)).oneWay
                      = kind == deck::ONE_WAY ? physics::one_way_face::UP : physics::one_way_face::OFF;
                    all.add(crate, "crate over him");
                }
            }
            return all;
        };
        std::vector<std::string> names = {};
        const auto expected = travel(jobs, deck::PLAIN, 150, true, build, &names);
        const auto actual = travel(jobs, deck::ONE_WAY, 150, true, build);
        // The crate jumps while the lift pushes, and he loses the ground now and then. So compare how deep it
        // ever comes, not every step.
        const auto lowest = [&](const std::vector<math::transform> &poses, usize player) {
            f32 result = 10.0f;
            for (usize i = player; i < poses.size(); i += names.size()) {
                result = std::min(result, poses[i + 1].position.y - poses[i].position.y);
            }
            return result;
        };
        for (usize player = 0; player < names.size(); player += 2) {
            CHECK_MESSAGE(lowest(actual, player) > lowest(expected, player) - 0.05f, names[player]);
        }
    }

    TEST_CASE("one_way - loads and players go through a loose one-way crate from beside") {
        core::jobs::job_system jobs = {};
        same_paths(jobs, deck::ABSENT, 100, true, [](physics_fixture &f, deck kind) {
            test_scene all = {};
            for (const f32 size : {0.5f, 1.2f}) {
                for (const f32 speed : {1.0f, 3.0f, 9.0f}) {
                    for (u32 who = 0; who < 5; ++who) {
                        const f32 z = all.next_lane();
                        (void)add_slab(f, deck::PLAIN, {0.0f, -0.5f, z}, {20.0f, 0.5f, 1.5f});
                        if (kind != deck::ABSENT) {
                            const auto crate = f.spawn_box({0.0f, size, z}, physics::motion_type::DYNAMIC,
                              {size, size, 1.2f});
                            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(crate)).oneWay
                              = physics::one_way_face::UP;
                        }
                        const f32 x = -size - 0.8f;
                        if (who == 4) {
                            const auto player = f.spawn_character({x, 0.0f, z});
                            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::character_controller>(player)).velocity.x
                              = speed;
                            all.add(player, "player at", speed, "through", size);
                        } else {
                            const auto what = LOADS[who];
                            all.add(throw_load(f, what, {x, half_height(what), z}, {speed, 0.0f, 0.0f}),
                              "load", who, "at", speed, "through", size);
                        }
                    }
                }
            }
            return all;
        }, [](const math::transform &pose) { return pose.position.x < 15.0f; });
    }

    TEST_CASE("one_way - a crate placed over an end is pushed off it as with One Way off") {
        core::jobs::job_system jobs = {};
        same_paths(jobs, deck::PLAIN, 40, true, [](physics_fixture &f, deck kind) {
            test_scene all = {};
            for (const f32 depth : {0.02f, 0.03f, 0.045f}) {
                for (const f32 over : {0.01f, 0.02f, 0.1f}) {
                    const f32 z = all.next_lane();
                    (void)add_slab(f, kind, {2.0f, -0.5f, z}, {2.0f, 0.5f, 1.5f});
                    all.add(throw_load(f, load::CRATE, {over - 0.5f, 0.5f - depth, z}, {}),
                      "placed", depth, "deep and", over, "over the end");
                }
            }
            return all;
        }, [](const math::transform &pose) { return pose.position.y > 0.44f; });
    }

    TEST_CASE("one_way - a slightly tilted crate falls past an end that its side scrapes") {
        core::jobs::job_system jobs = {};
        same_paths(jobs, deck::ABSENT, 30, true, [](physics_fixture &f, deck kind) {
            test_scene all = {};
            for (const f32 tilt : {-1.0f, -3.0f, -5.0f}) {
                for (const f32 fall : {1.0f, 4.0f}) {
                    const f32 z = all.next_lane();
                    (void)add_slab(f, kind, {2.0f, -0.5f, z}, {2.0f, 0.5f, 1.5f});
                    all.add(throw_load(f, load::CRATE, {-0.5f, 0.4f, z}, {0.0f, -fall, 0.0f}, tilt),
                      "tilted by", tilt, "falls at", fall);
                }
            }
            return all;
        });
    }

    TEST_CASE("one_way - a ball flies slanting onto an end as with One Way off") {
        core::jobs::job_system jobs = {};
        same_paths(jobs, deck::PLAIN, 60, true, [](physics_fixture &f, deck kind) {
            test_scene all = {};
            for (const f32 touch : {20.0f, 30.0f, 45.0f, 60.0f}) {
                for (const f32 speed : {1.0f, 3.0f, 8.0f}) {
                    const f32 z = all.next_lane();
                    (void)add_slab(f, kind, {2.0f, -0.5f, z}, {2.0f, 0.5f, 1.5f});
                    const math::vec3 out(-std::sin(math::radians(touch)), std::cos(math::radians(touch)), 0.0f);
                    const math::vec3 way(std::sqrt(0.5f), -std::sqrt(0.5f), 0.0f);
                    all.add(throw_load(f, load::BALL, math::vec3(0.0f, 0.0f, z) + 0.3f * out - 0.123f * way,
                      speed * way), "touches at", touch, "degrees, at", speed);
                }
            }
            return all;
        }, still_above);
    }

    TEST_CASE("one_way - a lift takes up what hangs over its end as with One Way off") {
        core::jobs::job_system jobs = {};
        same_paths(jobs, deck::PLAIN, 60, false, [](physics_fixture &f, deck kind) {
            test_scene all = {};
            for (const auto what : LOADS) {
                for (const f32 past : {0.1f, 0.4f}) {
                    for (const f32 speed : {0.3f, 1.0f, 3.0f}) {
                        const f32 z = all.next_lane();
                        const auto lift = add_slab(f, kind, {2.0f, -0.25f, z}, {2.0f, 0.25f, 1.5f}, 0.0f,
                          physics::motion_type::KINEMATIC);
                        CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(lift)).linearVelocity.y = speed;
                        const f32 half = half_height(what);
                        const f32 width = what == load::CAPSULE ? 0.5f : half;
                        all.add(throw_load(f, what, {-past * width, half + 0.113f, z}, {}),
                          "load", static_cast<int>(what), "past by", past, "lift at", speed);
                    }
                }
            }
            return all;
        }, still_above);
    }

    TEST_CASE("one_way - a spinning continuous ball lands on an end as with One Way off") {
        core::jobs::job_system jobs = {};
        same_paths(jobs, deck::PLAIN, 24, false, [](physics_fixture &f, deck kind) {
            test_scene all = {};
            for (const f32 spin : {-40.0f, 0.0f, 40.0f}) {
                for (const f32 past : {0.05f, 0.15f, 0.2f}) {
                    for (const f32 fall : {8.0f, 20.0f}) {
                        const f32 z = all.next_lane();
                        (void)add_slab(f, kind, {2.0f, -0.25f, z}, {2.0f, 0.25f, 1.5f});
                        const auto ball = throw_load(f, load::BALL, {-past, 0.7f, z}, {0.0f, -fall, 0.0f}, 0.0f,
                          physics::rigid_body_flags::CONTINUOUS_COLLISION);
                        CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(ball)).angularVelocity.z = spin;
                        all.add(ball, "spin", spin, "past by", past, "falls at", fall);
                    }
                }
            }
            return all;
        }, [](const math::transform &pose) { return pose.position.y > 0.0f; });
    }

    TEST_CASE("one_way - a clamp around the end of a platform stands on its second foot") {
        core::jobs::job_system jobs = {};
        same_paths(jobs, deck::PLAIN, 90, true, [](physics_fixture &f, deck kind) {
            test_scene all = {};
            for (const f32 gap : {0.01f, 0.03f}) {
                for (const f32 weight : {0.0f, 0.2f}) {
                    const f32 z = all.next_lane();
                    (void)add_slab(f, kind, {0.0f, -0.05f, z}, {2.0f, 0.05f, 1.5f});
                    const auto bar = f.spawn_box({0.0f, 0.25f, z}, physics::motion_type::DYNAMIC,
                      {0.5f, 0.05f, 0.3f});
                    const auto add = [&](const math::vec3 &at, const math::vec3 &half) {
                        const auto part = f.create_at(at);
                        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(part, scene::parent{bar}));
                        physics::box_collider box = {};
                        box.halfExtents = half;
                        CONJURE_REQUIRE_OK(f.world.add<physics::box_collider>(part, box));
                    };
                    // One foot stands on the platform from the start, the other is a little shorter. The jaw lies
                    // below the platform and never touches it.
                    add({-0.4f, -0.15f, 0.0f}, {0.05f, 0.1f, 0.3f});
                    add({0.4f, -0.15f + gap, 0.0f}, {0.05f, 0.1f, 0.3f});
                    add({weight, -0.65f, 0.0f}, {0.2f, 0.05f, 0.3f});
                    all.add(bar, "second foot shorter by", gap, "jaw at", weight);
                }
            }
            return all;
        });
    }

    TEST_CASE("one_way - an L shaped load lands again after a hop with its leg inside the platform") {
        core::jobs::job_system jobs = {};
        for (const bool joined : {false, true}) {
            CAPTURE(joined);
            physics_fixture f(jobs);
            if (joined) {
                (void)add_tiles(f, deck::ONE_WAY, true, 4, 1.0f, math::vec3(0.0f), [](u32) { return 0.0f; });
            } else {
                (void)add_slab(f, deck::ONE_WAY, {2.0f, -0.5f, 0.0f}, {2.0f, 0.5f, 1.5f});
            }
            const auto arm = f.spawn_box(math::vec3(0.55f, 0.5f, 0.0f));
            auto &body = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(arm));
            body.flags = physics::rigid_body_flags::LOCK_ROTATION;
            const auto leg = f.create_at(math::vec3(-0.8f, -0.8f, 0.0f));
            CONJURE_REQUIRE_OK(f.world.add<scene::parent>(leg, scene::parent{arm}));
            physics::box_collider end = {};
            end.halfExtents = math::vec3(0.2f, 0.5f, 0.2f);
            CONJURE_REQUIRE_OK(f.world.add<physics::box_collider>(leg, end));
            f.run_steps(5);
            for (u32 step = 0; step < 40; ++step) {
                CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(arm, {1.0f, 0.0f, 0.0f}));
                f.run_step();
                REQUIRE(std::abs(f.position_of(arm).y - 0.5f) < 0.01f);
            }
            for (const f32 hop : {0.5f, 1.0f, 2.0f}) {
                CAPTURE(hop);
                CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(arm, {0.0f, hop, 0.0f}));
                f.run_steps(40);
                CHECK(std::abs(f.position_of(arm).y - 0.5f) < 0.01f);
            }
        }
    }

    TEST_CASE("one_way - a leg under a lower step does not keep a load from landing on the upper one") {
        core::jobs::job_system jobs = {};
        same_paths(jobs, deck::PLAIN, 60, true, [](physics_fixture &f, deck kind) {
            test_scene all = {};
            for (const f32 fall : {0.0f, 2.0f}) {
                const f32 z = all.next_lane();
                const auto root = f.create_at({0.0f, 0.0f, z});
                physics::rigid_body still = {};
                still.motionType = physics::motion_type::STATIC;
                CONJURE_REQUIRE_OK(f.world.add<physics::rigid_body>(root, still));
                for (const math::vec3 &at : {math::vec3(-1.0f, -0.55f, 0.0f), math::vec3(1.0f, -0.05f, 0.0f)}) {
                    const auto step = f.create_at(at);
                    CONJURE_REQUIRE_OK(f.world.add<scene::parent>(step, scene::parent{root}));
                    physics::box_collider box = {};
                    box.halfExtents = {1.0f, 0.05f, 1.5f};
                    box.oneWay = kind == deck::ONE_WAY ? physics::one_way_face::UP : physics::one_way_face::OFF;
                    CONJURE_REQUIRE_OK(f.world.add<physics::box_collider>(step, box));
                }
                const auto plate = f.spawn_box({0.5f, 0.15f, z}, physics::motion_type::DYNAMIC, {0.4f, 0.05f, 0.3f});
                auto &body = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(plate));
                body.flags = physics::rigid_body_flags::LOCK_ROTATION;
                body.linearVelocity.y = -fall;
                const auto leg = f.create_at({-1.0f, -0.92f, 0.0f});
                CONJURE_REQUIRE_OK(f.world.add<scene::parent>(leg, scene::parent{plate}));
                physics::box_collider foot = {};
                foot.halfExtents = {0.1f, 0.1f, 0.3f};
                CONJURE_REQUIRE_OK(f.world.add<physics::box_collider>(leg, foot));
                all.add(plate, "falls at", fall);
            }
            return all;
        });
    }

    TEST_CASE("one_way - a crate that slid down an end finds no wall of its own there") {
        core::jobs::job_system jobs = {};
        constexpr u32 TURN = 30;
        constexpr u32 STEPS = 60;
        std::vector<std::string> names = {};
        const auto poses = travel(jobs, deck::ONE_WAY, STEPS, false, [](physics_fixture &f, deck kind) {
            test_scene all = {};
            std::vector<f32> speeds = {};
            for (const f32 gap : {0.0f, 0.002f, 0.01f}) {
                for (const f32 down : {0.6f, 1.5f}) {
                    const f32 z = all.next_lane();
                    (void)add_slab(f, kind, {2.0f, -0.5f, z}, {2.0f, 0.5f, 1.5f});
                    all.add(throw_load(f, load::CRATE, {-0.2f - gap, 0.5f, z}, {}, 0.0f,
                      physics::rigid_body_flags::LOCK_ROTATION), "gap", gap, "down at", down);
                    speeds.push_back(down);
                }
            }
            all.drive = [&f, speeds, actors = all.actors](u32 step) {
                for (usize i = 0; i < actors.size(); ++i) {
                    // It leaves the platform, slides down along the end, and turns towards it.
                    const math::vec3 velocity = step < 5 ? math::vec3(0.0f)
                      : step < 11 ? math::vec3(-3.0f, 0.0f, 0.0f)
                      : step < TURN ? math::vec3(0.0f, -speeds[i], 0.0f) : math::vec3(1.0f, 0.0f, 0.0f);
                    CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(actors[i], velocity));
                }
            };
            return all;
        }, &names);
        for (usize i = 0; i < names.size(); ++i) {
            const auto &before = poses[(TURN - 1) * names.size() + i].position;
            const auto way = poses[poses.size() - names.size() + i].position - before;
            const math::vec3 expected(static_cast<f32>(STEPS - TURN) * STEP, 0.0f, 0.0f);
            CHECK_MESSAGE(glm::length(way - expected) < CLOSE, names[i], "went ", way.x, " ", way.y);
        }
    }

    TEST_CASE("one_way - a drop that ends in a gap between two platforms leaves the crate held") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        // The crate hangs in the gap, one edge down. Half of each side is an ordinary body.
        std::array<ecs::entity, 2> decks = {};
        std::array<ecs::entity, 2> plain = {};
        for (usize i = 0; i < 2; ++i) {
            const f32 x = i == 0 ? -2.3f : 2.3f;
            decks[i] = add_slab(f, deck::ONE_WAY, {x, -0.25f, -0.75f}, {2.0f, 0.25f, 0.75f});
            plain[i] = add_slab(f, deck::PLAIN, {x, -0.25f, 0.75f}, {2.0f, 0.25f, 0.75f});
        }
        const auto crate = throw_load(f, load::CRATE, {0.0f, 0.42f, 0.0f}, {}, 45.0f,
          physics::rigid_body_flags::LOCK_ROTATION);
        f.run_steps(40);
        const f32 height = f.position_of(crate).y;
        REQUIRE(height > 0.3f);
        for (const auto deck : decks) {
            REQUIRE(f.physics.drop_through(crate, deck));
        }
        f.run_steps(40);
        REQUIRE(std::abs(f.position_of(crate).y - height) < 0.01f);
        for (const auto body : plain) {
            CONJURE_REQUIRE_OK(f.world.destroy_entity(body));
        }
        CONJURE_REQUIRE_OK(f.physics.wake(crate));
        f.run_steps(60);
        CHECK(std::abs(f.position_of(crate).y - height) < 0.01f);
    }

    TEST_CASE("one_way - a sleeping one-way crate rides a load when their lift starts") {
        core::jobs::job_system jobs = {};
        for (const f32 speed : {1.0f, 3.0f}) {
            CAPTURE(speed);
            const auto heights = [&](bool enabled) {
                physics_fixture f(jobs);
                const auto lift = add_slab(f, deck::PLAIN, math::vec3(0.0f, -0.5f, 0.0f), math::vec3(2.0f, 0.5f, 2.0f),
                  0.0f, physics::motion_type::KINEMATIC);
                const auto below = f.spawn_box(math::vec3(0.0f, 0.5f, 0.0f));
                const auto above = f.spawn_box(math::vec3(0.0f, 1.5f, 0.0f));
                CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(above)).oneWay
                  = enabled ? physics::one_way_face::UP : physics::one_way_face::OFF;
                f.run_steps(120);
                REQUIRE(f.physics.is_sleeping(below));
                REQUIRE(f.physics.is_sleeping(above));
                CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(lift, {0.0f, speed, 0.0f}));
                CONJURE_REQUIRE_OK(f.physics.wake(below));
                CONJURE_REQUIRE_OK(f.physics.wake(above));
                std::vector<f32> result = {};
                for (u32 step = 0; step < 60; ++step) {
                    f.run_step();
                    result.push_back(f.position_of(above).y);
                }
                return result;
            };
            const auto expected = heights(false);
            const auto actual = heights(true);
            for (usize i = 0; i < expected.size(); ++i) {
                CHECK(std::abs(expected[i] - actual[i]) < CLOSE);
            }
        }
    }

    TEST_CASE("one_way - a crate teleported from a platform to beside it goes in") {
        core::jobs::job_system jobs = {};
        same_paths(jobs, deck::ABSENT, 50, false, [](physics_fixture &f, deck kind) {
            test_scene all = {};
            std::vector<f32> depths = {};
            for (const f32 under : {0.01f, 0.03f, 0.045f}) {
                const f32 z = all.next_lane();
                (void)add_slab(f, kind, {2.0f, -0.5f, z}, {2.0f, 0.5f, 1.5f});
                all.add(throw_load(f, load::CRATE, {2.0f, 0.5f, z}, {}), "bottom under the top by", under);
                depths.push_back(under);
            }
            all.drive = [&f, depths, actors = all.actors](u32 step) {
                for (usize i = 0; step == 10 && i < actors.size(); ++i) {
                    auto pose = *f.physics.body_pose(actors[i]);
                    pose.position.x = -0.55f;
                    pose.position.y = 0.5f - depths[i];
                    CONJURE_REQUIRE_OK(f.physics.teleport(actors[i], pose));
                    CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(actors[i], {2.0f, 0.0f, 0.0f}));
                }
            };
            return all;
        });
    }

    TEST_CASE("one_way - bodies climb mesh stairs of four centimetres as with One Way off") {
        core::jobs::job_system jobs = {};
        for (const f32 tread : {0.1f, 0.2f, 0.5f}) {
            CAPTURE(tread);
            const loaded_mesh stairs(sheet(static_cast<u32>(std::lround(12.0f / (0.5f * tread))), 0.5f * tread,
              [tread](f32 x, f32) {
                  // Every second row of points rises, so a tread and a slanted riser take turns.
                  return x < 2.0f ? 0.0f : 0.04f * std::ceil((x - 2.0f) / tread - 0.01f);
              }));
            same_paths(jobs, deck::PLAIN, 60, true, [&](physics_fixture &f, deck kind) {
                test_scene all = {};
                for (const auto what : {load::BALL, load::CAPSULE}) {
                    for (const f32 speed : {2.0f, 4.0f, 6.0f}) {
                        const f32 z = all.next_lane();
                        add_mesh(f, kind, stairs, {-3.0f, 0.0f, z});
                        all.add(throw_load(f, what, {-1.5f, half_height(what), z}, {speed, 0.0f, 0.0f}),
                          "load", static_cast<int>(what), "at", speed);
                    }
                }
                return all;
            }, [](const math::transform &pose) { return pose.position.x < 8.0f && pose.position.y < 1.8f; });
        }
    }

    TEST_CASE("one_way - the bottom of a closed mesh neither stops nor catches anything") {
        core::jobs::job_system jobs = {};
        const loaded_mesh thick(closed_slab(6.0f, -1.0f, 0.0f, 0.0f));
        const loaded_mesh thin(closed_slab(6.0f, -0.2f, 0.0f, 0.0f));
        same_paths(jobs, deck::ABSENT, 70, true, [&](physics_fixture &f, deck kind) {
            test_scene all = {};
            for (const bool isThick : {false, true}) {
                for (const f32 up : {3.0f, 4.5f, 5.5f}) {
                    for (const f32 tilt : {0.0f, 20.0f}) {
                        for (u32 who = 0; who < 5; ++who) {
                            const f32 z = all.next_lane();
                            (void)add_slab(f, deck::PLAIN, {0.0f, -4.5f, z}, {3.0f, 0.5f, 1.5f});
                            // Its top is out of reach, so all of them turn round inside or below it.
                            add_mesh(f, kind, isThick ? thick : thin, {-3.0f, 0.1f, z});
                            const f32 bottom = -0.1f - up * up / (2.0f * GRAVITY);
                            if (who == 4) {
                                const auto player = f.spawn_character({0.0f, bottom, z});
                                CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::character_controller>(player))
                                  .velocity.y = up;
                                all.add(player, "player up at", up, "thick", isThick);
                            } else {
                                const auto what = LOADS[who];
                                const f32 half = what == load::CRATE || what == load::SMALL_CRATE
                                  ? reach_down(what, tilt) : half_height(what);
                                all.add(throw_load(f, what, {0.0f, bottom + half, z}, {0.3f, up, 0.0f}, tilt),
                                  "load", who, "up at", up, "tilted by", tilt, "thick", isThick);
                            }
                        }
                    }
                }
            }
            return all;
        }, [](const math::transform &pose) { return pose.position.y > -2.5f; });
    }

    TEST_CASE("one_way - a crate flies against the slope of a stretched hull as with One Way off") {
        core::jobs::job_system jobs = {};
        const std::array<math::vec3, 6> points = {{
          {0.0f, 0.0f, -1.0f}, {2.0f, 0.0f, -1.0f}, {2.0f, 1.0f, -1.0f},
          {0.0f, 0.0f, 1.0f}, {2.0f, 0.0f, 1.0f}, {2.0f, 1.0f, 1.0f}
        }};
        const std::array<u32, 24> indices = {
          0, 2, 1, 3, 4, 5, 0, 1, 4, 0, 4, 3, 1, 2, 5, 1, 5, 4, 0, 3, 5, 0, 5, 2
        };
        auto made = physics::collision_mesh_asset::from_geometry(points, indices);
        CONJURE_REQUIRE_OK(made);
        const loaded_mesh wedge(std::move(made).value());
        same_paths(jobs, deck::PLAIN, 40, true, [&](physics_fixture &f, deck kind) {
            test_scene all = {};
            for (const math::vec3 &scale : {math::vec3(1.0f), math::vec3(2.0f, 1.5f, 1.2f), math::vec3(0.7f)}) {
                for (const f32 speed : {3.0f, 8.0f}) {
                    for (const f32 height : {0.05f, 0.4f}) {
                        const f32 z = all.next_lane();
                        const auto base = f.create_at({0.0f, 0.0f, z});
                        CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::local_transform>(base)).scale = scale;
                        physics::convex_collider hull = {};
                        hull.mesh = wedge.ref();
                        hull.oneWay = kind == deck::ONE_WAY ? physics::one_way_face::UP : physics::one_way_face::OFF;
                        CONJURE_REQUIRE_OK(f.world.add<physics::convex_collider>(base, hull));
                        const auto crate = throw_load(f, load::SMALL_CRATE, {-0.5f, 0.25f + height, z},
                          {speed, 0.0f, 0.0f});
                        CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(crate)).gravityFactor = 0.0f;
                        all.add(crate, "scale", scale.x, "at", speed, "over the foot of the slope by", height);
                    }
                }
            }
            return all;
        });
    }

    TEST_CASE("one_way - the whole load goes through after a drop, with its other end over the platform") {
        core::jobs::job_system jobs = {};
        for (const f32 drift : {0.0f, -1.5f, -3.0f}) {
            CAPTURE(drift);
            physics_fixture f(jobs);
            const auto platform = add_slab(f, deck::ONE_WAY, {4.0f, -0.05f, 0.0f}, {4.0f, 0.05f, 1.5f});
            // Two boxes on one slanted bar. The lower one is through, and past the end, long before the other.
            const auto low = throw_load(f, load::SMALL_CRATE, {0.3f, 0.25f, 0.0f}, {}, 0.0f,
              physics::rigid_body_flags::LOCK_ROTATION);
            const auto high = f.create_at(math::vec3(1.5f, 0.5f, 0.0f));
            CONJURE_REQUIRE_OK(f.world.add<scene::parent>(high, scene::parent{low}));
            physics::box_collider box = {};
            box.halfExtents = math::vec3(0.25f);
            CONJURE_REQUIRE_OK(f.world.add<physics::box_collider>(high, box));
            f.run_steps(10);
            REQUIRE(std::abs(f.position_of(low).y - 0.25f) < 0.01f);
            CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(low, {drift, 0.0f, 0.0f}));
            REQUIRE(f.physics.drop_through(low, platform));
            f.run_steps(60);
            CHECK(f.position_of(low).y < -1.5f);
        }
    }

    TEST_CASE("one_way - a drop that a falling lift outruns ends after two seconds") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto lift = add_slab(f, deck::ONE_WAY, {0.0f, -0.5f, 0.0f}, {2.0f, 0.5f, 1.5f}, 0.0f,
          physics::motion_type::KINEMATIC);
        const auto crate = throw_load(f, load::CRATE, {0.0f, 0.5f, 0.0f}, {});
        f.run_steps(10);
        REQUIRE(f.physics.drop_through(crate, lift));
        f32 speed = 0.0f;
        for (u32 step = 0; step < 130; ++step) {
            speed -= 1.02f * GRAVITY * STEP;
            CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(lift, {0.0f, speed, 0.0f}));
            f.run_step();
            if (step == 60) {
                // It is asked again while it is out of reach.
                CHECK(f.physics.drop_through(crate, lift));
            }
        }
        CHECK_FALSE(f.physics.drop_through(crate, lift));
        CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(lift, {0.0f, 0.9f * speed, 0.0f}));
        f.run_steps(60);
        CHECK(std::abs(f.position_of(crate).y - f.position_of(lift).y - 1.0f) < 0.02f);
    }

    TEST_CASE("one_way - a drop goes on when the platform or its piece moves right after the call") {
        core::jobs::job_system jobs = {};
        for (const u32 route : {0u, 1u, 2u}) {
            for (const bool player : {false, true}) {
                CAPTURE(route);
                CAPTURE(player);
                physics_fixture f(jobs);
                const auto root = f.create_at(math::vec3(0.0f));
                physics::rigid_body body = {};
                body.motionType = physics::motion_type::KINEMATIC;
                CONJURE_REQUIRE_OK(f.world.add<physics::rigid_body>(root, body));
                const auto tile = f.create_at(math::vec3(0.0f, -0.1f, 0.0f));
                CONJURE_REQUIRE_OK(f.world.add<scene::parent>(tile, scene::parent{root}));
                physics::box_collider box = {};
                box.halfExtents = math::vec3(4.0f, 0.1f, 1.5f);
                box.oneWay = physics::one_way_face::UP;
                CONJURE_REQUIRE_OK(f.world.add<physics::box_collider>(tile, box));
                const auto actor = player ? f.spawn_character(math::vec3(0.0f))
                  : throw_load(f, load::CRATE, {0.0f, 0.5f, 0.0f}, {});
                f.run_steps(20);
                REQUIRE(f.physics.drop_through(actor, root));
                if (route == 0) {
                    math::transform pose = {};
                    pose.position = {0.2f, 0.01f, 0.0f};
                    CONJURE_REQUIRE_OK(f.physics.teleport(root, pose));
                }
                for (u32 step = 0; step < 60; ++step) {
                    if (route != 0 && step < 12) {
                        auto &place = CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::local_transform>(tile)).position;
                        place.y -= (route == 1 ? 2.0f : 5.0f) * STEP;
                    }
                    f.run_step();
                }
                CHECK(f.position_of(actor).y < -2.0f);
            }
        }
    }

    TEST_CASE("one_way - a crate inside a platform stands on nothing that it could drop through") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto platform = add_slab(f, deck::ONE_WAY, {0.0f, -0.5f, 0.0f}, {3.0f, 0.5f, 1.5f});
        const auto crate = throw_load(f, load::CRATE, {0.0f, 0.44f - 10.0f * STEP, 0.0f}, {0.0f, 1.0f, 0.0f});
        CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(crate)).gravityFactor = 0.0f;
        for (u32 step = 0; step < 10; ++step) {
            f.run_step();
            CHECK_FALSE(f.physics.drop_through(crate, platform));
        }
    }

    TEST_CASE("one_way - a player who jumps low goes into a platform that would be a step on foot") {
        core::jobs::job_system jobs = {};
        same_paths(jobs, deck::ABSENT, 60, true, [](physics_fixture &f, deck kind) {
            test_scene all = {};
            std::vector<f32> speeds = {};
            for (const f32 speed : {2.0f, 3.0f, 5.0f}) {
                for (const f32 away : {0.2f, 0.25f, 0.3f, 0.35f, 0.4f}) {
                    const f32 z = all.next_lane();
                    (void)add_slab(f, deck::PLAIN, {0.0f, -0.5f, z}, {12.0f, 0.5f, 1.5f});
                    (void)add_slab(f, kind, {3.0f, 0.15f, z}, {3.0f, 0.15f, 1.5f});
                    all.add(f.spawn_character({-0.3f - away, 0.0f, z}), "at", speed, "from", away);
                    speeds.push_back(speed);
                }
            }
            all.drive = [&f, speeds, players = all.actors](u32 step) {
                for (usize i = 0; step == 20 && i < players.size(); ++i) {
                    CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::character_controller>(players[i])).velocity
                      = {speeds[i], 1.5f, 0.0f};
                }
            };
            return all;
        }, [](const math::transform &pose) { return pose.position.x < 3.0f; });
    }

    TEST_CASE("one_way - a player climbs a step inside a platform that he has entered from beside") {
        core::jobs::job_system jobs = {};
        const auto build = [](bool outer) {
            return [outer](physics_fixture &f, deck kind) {
                test_scene all = {};
                for (const f32 speed : {1.0f, 3.0f}) {
                    for (const f32 step : {0.25f, 0.3f}) {
                        const f32 z = all.next_lane();
                        (void)add_slab(f, deck::PLAIN, {0.0f, -0.5f, z}, {12.0f, 0.5f, 1.5f});
                        (void)add_slab(f, kind, {4.0f, 0.5f * step, z}, {3.0f, 0.5f * step, 1.5f});
                        // Too high for a step, so he goes in from beside and finds the lower step in there.
                        (void)add_slab(f, outer ? kind : deck::ABSENT, {3.0f, 0.4f, z}, {4.0f, 0.05f, 1.5f});
                        const auto player = f.spawn_character({-1.8f, 0.0f, z});
                        CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::character_controller>(player)).velocity.x
                          = speed;
                        all.add(player, "at", speed, "step", step);
                    }
                }
                return all;
            };
        };
        std::vector<std::string> names = {};
        const auto expected = travel(jobs, deck::ONE_WAY, 200, true, build(false), &names);
        const auto actual = travel(jobs, deck::ONE_WAY, 200, true, build(true));
        for (usize i = 0; i < expected.size(); ++i) {
            CHECK_MESSAGE(glm::length(expected[i].position - actual[i].position) < CLOSE,
              names[i % names.size()], "step ", i / names.size());
        }
    }

    TEST_CASE("one_way - a player falls fast onto an end as with One Way off") {
        core::jobs::job_system jobs = {};
        same_paths(jobs, deck::PLAIN, 60, true, [](physics_fixture &f, deck kind) {
            test_scene all = {};
            for (const f32 past : {0.0f, 0.08f, 0.15f, 0.2f}) {
                for (const f32 fall : {2.0f, 6.0f, 10.0f, 15.0f}) {
                    const f32 z = all.next_lane();
                    (void)add_slab(f, kind, {2.0f, -0.25f, z}, {2.0f, 0.25f, 1.5f});
                    const auto player = f.spawn_character({-past, 1.37f, z});
                    CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::character_controller>(player)).velocity.y = -fall;
                    all.add(player, "past by", past, "falls at", fall);
                }
            }
            return all;
        }, [](const math::transform &pose) { return pose.position.y > -0.1f; });
    }

    TEST_CASE("one_way - a crate flies from a floor to a level platform across a wide gap") {
        core::jobs::job_system jobs = {};
        for (const u32 others : {0u, 40u}) {
            CAPTURE(others);
            for (const f32 speed : {8.0f, 12.0f, 20.0f}) {
                for (const f32 gap : {0.3f, 0.6f, 0.9f, 1.2f, 1.6f}) {
                    CAPTURE(speed);
                    CAPTURE(gap);
                    if (0.5f * GRAVITY * (gap + 0.1f) * (gap + 0.1f) / (speed * speed) > 0.045f) {
                        continue;       // too far down to be the same floor
                    }
                    same_paths(jobs, deck::PLAIN, 50, true, [&](physics_fixture &f, deck kind) {
                        test_scene all = {};
                        (void)add_slab(f, deck::PLAIN, {-10.0f, -0.5f, 0.0f}, {10.0f, 0.5f, 1.5f});
                        (void)add_slab(f, kind, {gap + 15.0f, -0.5f, 0.0f}, {15.0f, 0.5f, 1.5f});
                        for (u32 i = 0; i < others; ++i) {
                            (void)add_slab(f, kind, {200.0f + 10.0f * static_cast<f32>(i), 0.0f, 0.0f},
                              math::vec3(0.5f));
                        }
                        all.add(throw_load(f, load::CRATE, {-4.0f, 0.5f, 0.0f}, {speed, 0.0f, 0.0f}), "crate");
                        return all;
                    });
                }
            }
        }
    }

    TEST_CASE("one_way - a crate thrown down just after it came out on top lands there") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        test_scene all = {};
        std::vector<f32> speeds = {};
        constexpr u32 TURN = 10;
        constexpr f32 RISE = 3.0f;
        for (const f32 above : {0.002f, 0.015f, 0.04f, 0.055f, 0.09f, 0.14f, 0.19f}) {
            for (const f32 down : {2.0f, 6.0f}) {
                for (const auto what : LOADS) {
                    const f32 z = all.next_lane();
                    (void)add_slab(f, deck::ONE_WAY, {0.0f, -0.05f, z}, {2.0f, 0.05f, 1.5f});
                    const f32 start = above - RISE * STEP * static_cast<f32>(TURN);
                    all.add(throw_load(f, what, {0.0f, half_height(what) + start, z}, {0.0f, RISE, 0.0f}, 0.0f,
                      physics::rigid_body_flags::LOCK_ROTATION, {0.0f, 0.0f}),
                      "load", static_cast<int>(what), "above by", above, "down at", down);
                    speeds.push_back(down);
                    CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(all.actors.back())).gravityFactor = 0.0f;
                }
            }
        }
        for (u32 step = 0; step < 60; ++step) {
            for (usize i = 0; step == TURN && i < all.actors.size(); ++i) {
                CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(all.actors[i], {0.0f, -speeds[i], 0.0f}));
            }
            f.run_step();
        }
        for (usize i = 0; i < all.actors.size(); ++i) {
            const f32 bottom = f.position_of(all.actors[i]).y - half_height(LOADS[i % std::size(LOADS)]);
            CHECK_MESSAGE(bottom > -0.01f, all.names[i], "at ", bottom);
        }
    }

    TEST_CASE("one_way - a crate that falls past an end within one update of many collision steps goes in") {
        core::jobs::job_system jobs = {};
        constexpr u32 COLLISION_STEPS = 8;
        for (const bool lands : {false, true}) {
            CAPTURE(lands);
            same_paths(jobs, lands ? deck::PLAIN : deck::ABSENT, 12, false, [lands](physics_fixture &f, deck kind) {
                test_scene all = {};
                for (const f32 above : {0.002f, 0.01f, 0.02f}) {
                    for (const f32 gap : {0.062f, 0.065f, 0.068f}) {
                        for (const auto what : {load::CRATE, load::SMALL_CRATE}) {
                            const f32 z = all.next_lane();
                            (void)add_slab(f, kind, {3.0f, -0.5f, z}, {3.0f, 0.5f, 1.5f});
                            // It is above the platform as the update starts, and beside it as they meet.
                            const f32 half = half_height(what);
                            all.add(throw_load(f, what, {lands ? 1.0f : -half - gap, half + above, z},
                              {lands ? 2.0f : 4.5f, -9.0f, 0.0f}, 0.0f, physics::rigid_body_flags::LOCK_ROTATION),
                              "above by", above, "gap", gap, "load", static_cast<int>(what));
                        }
                    }
                }
                return all;
            }, [](const math::transform &) { return true; }, COLLISION_STEPS);
        }
    }

    TEST_CASE("one_way - a crate asleep inside a loose one-way crate stays there when it wakes") {
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        (void)f.spawn_ground();
        std::vector<ecs::entity> inner = {};
        std::vector<ecs::entity> outer = {};
        for (const f32 size : {0.5f, 0.8f}) {
            const f32 x = 5.0f * static_cast<f32>(outer.size());
            outer.push_back(f.spawn_box({x, size, 0.0f}, physics::motion_type::DYNAMIC, math::vec3(size)));
            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::box_collider>(outer.back())).oneWay
              = physics::one_way_face::UP;
            inner.push_back(throw_load(f, load::SMALL_CRATE, {x - size - 0.4f, 0.25f, 0.0f}, {}, 0.0f,
              physics::rigid_body_flags::ALLOW_SLEEPING, {0.5f, 0.0f}));
        }
        // Deep inside, the way out through the underside is the shortest.
        for (u32 step = 0; step < 50; ++step) {
            for (const auto crate : inner) {
                CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(crate, {1.0f, 0.0f, 0.0f}));
            }
            f.run_step();
        }
        f.run_steps(150);
        for (usize i = 0; i < inner.size(); ++i) {
            CAPTURE(i);
            REQUIRE(f.physics.is_sleeping(inner[i]));
            REQUIRE(f.physics.is_sleeping(outer[i]));
            const auto before = f.position_of(inner[i]);
            const auto around = f.position_of(outer[i]);
            REQUIRE(std::abs(before.x - around.x) < around.y);
            CONJURE_REQUIRE_OK(f.physics.wake(inner[i]));
            f.run_steps(20);
            CHECK(glm::length(f.position_of(inner[i]) - before) < CLOSE);
            CHECK(glm::length(f.position_of(outer[i]) - around) < CLOSE);
        }
    }

    TEST_CASE("one_way - an L shaped load that bumped its head lands with its leg inside the platform") {
        core::jobs::job_system jobs = {};
        for (const bool joined : {false, true}) {
            for (const f32 room : {0.03f, 0.1f, 0.2f}) {
                CAPTURE(joined);
                CAPTURE(room);
                physics_fixture f(jobs);
                if (joined) {
                    (void)add_tiles(f, deck::ONE_WAY, true, 4, 1.0f, math::vec3(0.0f), [](u32) { return 0.0f; });
                } else {
                    (void)add_slab(f, deck::ONE_WAY, {2.0f, -0.5f, 0.0f}, {2.0f, 0.5f, 1.5f});
                }
                // Its arm forgets the platform at the ceiling, and its leg has never come from above.
                (void)add_slab(f, deck::PLAIN, {2.0f, 1.5f + room, 0.0f}, {3.0f, 0.5f, 1.5f});
                const auto arm = f.spawn_box(math::vec3(0.55f, 0.5f, 0.0f));
                CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(arm)).flags
                  = physics::rigid_body_flags::LOCK_ROTATION;
                const auto leg = f.create_at(math::vec3(-0.8f, -0.8f, 0.0f));
                CONJURE_REQUIRE_OK(f.world.add<scene::parent>(leg, scene::parent{arm}));
                physics::box_collider end = {};
                end.halfExtents = math::vec3(0.2f, 0.5f, 0.2f);
                CONJURE_REQUIRE_OK(f.world.add<physics::box_collider>(leg, end));
                f.run_steps(5);
                for (u32 step = 0; step < 40; ++step) {
                    CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(arm, {1.0f, 0.0f, 0.0f}));
                    f.run_step();
                }
                for (u32 hop = 0; hop < 3; ++hop) {
                    CAPTURE(hop);
                    CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(arm, {0.0f, 3.0f, 0.0f}));
                    f.run_steps(40);
                    CHECK(std::abs(f.position_of(arm).y - 0.5f) < 0.01f);
                }
            }
        }
    }

    TEST_CASE("one_way - a player falls fast onto an end from any height as with One Way off") {
        core::jobs::job_system jobs = {};
        same_paths(jobs, deck::PLAIN, 40, true, [](physics_fixture &f, deck kind) {
            test_scene all = {};
            for (const f32 past : {0.15f, 0.27f}) {
                for (const f32 fall : {8.0f, 10.0f, 20.0f}) {
                    for (u32 i = 0; i < 12; ++i) {
                        const f32 z = all.next_lane();
                        (void)add_slab(f, kind, {2.0f, -0.25f, z}, {2.0f, 0.25f, 1.5f});
                        const auto player = f.spawn_character({-past, 1.0f + 0.015f * static_cast<f32>(i), z});
                        CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::character_controller>(player)).velocity.y
                          = -fall;
                        all.add(player, "past by", past, "falls at", fall, "from", i);
                    }
                }
            }
            return all;
        }, [](const math::transform &pose) { return pose.position.y > -0.1f; });
    }

    TEST_CASE("one_way - a crate placed over an end of a sheet is pushed off it as with One Way off") {
        core::jobs::job_system jobs = {};
        const loaded_mesh thin(sheet(8, 0.5f, [](f32, f32) { return 0.0f; }));
        same_paths(jobs, deck::PLAIN, 20, true, [&](physics_fixture &f, deck kind) {
            test_scene all = {};
            for (const f32 depth : {0.02f, 0.03f, 0.04f}) {
                for (const f32 over : {0.01f, 0.02f}) {
                    const f32 z = all.next_lane();
                    add_mesh(f, kind, thin, {0.0f, 0.0f, z});
                    all.add(throw_load(f, load::CRATE, {over - 0.5f, 0.5f - depth, z}, {}),
                      "placed", depth, "deep and", over, "over the end");
                }
            }
            return all;
        }, [](const math::transform &pose) { return pose.position.y > 0.44f; });
    }

    TEST_CASE("one_way - a load that hops from tile to tile lands on a kerb as with One Way off") {
        core::jobs::job_system jobs = {};
        same_paths(jobs, deck::PLAIN, 40, true, [](physics_fixture &f, deck kind) {
            test_scene all = {};
            std::vector<math::vec3> hop = {};
            for (const auto what : {load::CRATE, load::BALL}) {
                for (const f32 lip : {0.035f, 0.045f}) {
                    for (const f32 up : {0.6f, 1.0f}) {
                        for (const f32 way : {0.75f, 0.85f, 0.9f, 0.93f}) {
                            const f32 z = all.next_lane();
                            const f32 half = half_height(what);
                            constexpr f32 FAST = 5.0f;
                            (void)add_slab(f, kind, {-2.0f, -0.5f, z}, {2.0f, 0.5f, 1.5f});
                            (void)add_slab(f, kind, {4.0f, lip - 0.5f, z}, {4.0f, 0.5f, 1.5f});
                            // It is still in the air as it comes to the kerb, and already lower than its top.
                            const f32 flight = way * 2.0f * up / GRAVITY;
                            const f32 ahead = what == load::CRATE ? half : 0.5f * half;
                            all.add(throw_load(f, what, {-ahead - FAST * flight, half, z}, {}),
                              "load", static_cast<int>(what), "lip", lip, "up at", up, "way", way);
                            hop.emplace_back(FAST, up, 0.0f);
                        }
                    }
                }
            }
            all.drive = [&f, hop, actors = all.actors](u32 step) {
                for (usize i = 0; step == 5 && i < actors.size(); ++i) {
                    CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(actors[i], hop[i]));
                }
            };
            return all;
        });
    }

    TEST_CASE("one_way - loads and players drop from shelf to shelf of a moving rack, one shelf at a time") {
        core::jobs::job_system jobs = {};
        constexpr f32 APART = 0.8f;
        for (const u32 collisionSteps : {1u, 4u}) {
            for (const bool whole : {false, true}) {
                CAPTURE(collisionSteps);
                CAPTURE(whole);
                auto settings = test_settings();
                settings.collisionSteps = collisionSteps;
                physics_fixture f(jobs, settings);
                physics::rigid_body moving = {};
                moving.motionType = physics::motion_type::KINEMATIC;
                moving.linearVelocity.y = -0.4f;
                std::vector<ecs::entity> racks = {};
                std::vector<std::vector<ecs::entity>> shelves = {};
                for (u32 lane = 0; lane < 3; ++lane) {
                    racks.push_back(f.create_at({10.0f * static_cast<f32>(lane), 0.0f, 0.0f}));
                    CONJURE_REQUIRE_OK(f.world.add<physics::rigid_body>(racks.back(), moving));
                    auto &rack = shelves.emplace_back();
                    for (u32 i = 0; i < 4; ++i) {
                        rack.push_back(f.create_at({0.0f, -0.05f - APART * static_cast<f32>(i), 0.0f}));
                        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(rack.back(), scene::parent{racks.back()}));
                        physics::box_collider box = {};
                        box.halfExtents = {2.0f, 0.05f, 1.5f};
                        box.oneWay = physics::one_way_face::UP;
                        CONJURE_REQUIRE_OK(f.world.add<physics::box_collider>(rack.back(), box));
                    }
                }
                const std::vector<ecs::entity> actors = {
                  throw_load(f, load::BALL, {0.0f, 0.3f, 0.0f}, moving.linearVelocity),
                  spawn_table(f, {10.0f, 0.0f, 0.0f}, moving.linearVelocity), f.spawn_character({20.0f, 0.0f, 0.0f})};
                f.run_steps(10);
                std::vector<f32> above = {};
                for (usize i = 0; i < actors.size(); ++i) {
                    above.push_back(f.position_of(actors[i]).y - f.position_of(racks[i]).y);
                }
                for (u32 shelf = 0; shelf < 3; ++shelf) {
                    CAPTURE(shelf);
                    for (usize i = 0; i < actors.size(); ++i) {
                        CHECK(f.physics.drop_through(actors[i], whole ? racks[i] : shelves[i][shelf]));
                    }
                    f.run_steps(50);
                    for (usize i = 0; i < actors.size(); ++i) {
                        CAPTURE(i);
                        const f32 height = f.position_of(actors[i]).y - f.position_of(racks[i]).y;
                        CHECK(std::abs(height - above[i] + APART * static_cast<f32>(shelf + 1)) < 0.02f);
                    }
                }
            }
        }
    }

    TEST_CASE("one_way - a small crate that a heavy one hits holds on a seam as with One Way off") {
        core::jobs::job_system jobs = {};
        same_paths(jobs, deck::PLAIN, 90, true, [](physics_fixture &f, deck kind) {
            test_scene all = {};
            for (const f32 light : {1.0f, 5.0f}) {
                for (const f32 heavy : {100.0f, 10000.0f}) {
                    const f32 z = all.next_lane();
                    (void)add_slab(f, kind, {0.0f, -0.05f, z}, {3.0f, 0.05f, 1.5f});
                    const f32 half = half_height(load::BALL);
                    const auto low = throw_load(f, load::BALL, {0.0f, half, z}, {}, 0.0f, {}, {0.5f, 0.0f});
                    CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(low)).mass = light;
                    all.add(low, "light", light, "heavy", heavy);
                    const auto high = throw_load(f, load::CRATE, {0.03f, 2.0f * half + 1.0f, z}, {}, 0.0f, {},
                      {0.5f, 0.0f});
                    CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(high)).mass = heavy;
                    all.add(high, "heavy one on", light);
                }
            }
            return all;
        });
    }

    TEST_CASE("one_way - a ball rolls fast up a ramp and through a deck above it") {
        core::jobs::job_system jobs = {};
        const loaded_mesh thin(sheet(20, 0.5f, [](f32, f32) { return 0.0f; }));
        same_paths(jobs, deck::ABSENT, 80, true, [&](physics_fixture &f, deck kind) {
            test_scene all = {};
            for (const bool box : {false, true}) {
                for (const f32 slope : {15.0f, 30.0f, 45.0f}) {
                    for (const f32 radius : {0.3f, 0.5f}) {
                        for (const f32 speed : {8.0f, 12.0f}) {
                            const f32 z = all.next_lane();
                            const auto ramp = turned(slope);
                            const math::vec3 middle(0.0f, 0.0f, z);
                            (void)add_slab(f, deck::PLAIN, middle + ramp * math::vec3(0.0f, -0.1f, 0.0f),
                              {5.0f, 0.1f, 1.5f}, slope);
                            if (box) {
                                (void)add_slab(f, kind, {0.0f, -0.05f, z}, {5.0f, 0.05f, 1.5f});
                            } else {
                                add_mesh(f, kind, thin, {-5.0f, 0.0f, z});
                            }
                            const auto ball = f.spawn_sphere(
                              middle + ramp * math::vec3(-2.0f - radius * 3.0f, radius, 0.0f), radius);
                            auto &body = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(ball));
                            body.linearVelocity = ramp * math::vec3(speed, 0.0f, 0.0f);
                            body.flags = physics::rigid_body_flags::NONE;
                            all.add(ball, box ? "box" : "sheet", "slope", slope, "radius", radius, "speed", speed);
                        }
                    }
                }
            }
            return all;
        }, [](const math::transform &pose) { return pose.position.x < 3.0f && pose.position.y < 1.2f; });
    }

    TEST_CASE("one_way - a spinning continuous plank lands beside an end as with One Way off") {
        core::jobs::job_system jobs = {};
        same_paths(jobs, deck::PLAIN, 30, true, [](physics_fixture &f, deck kind) {
            test_scene all = {};
            for (const f32 x : {0.1f, 0.4f}) {
                for (const f32 fall : {6.0f, 13.0f}) {
                    for (const f32 spin : {-15.0f, -8.0f, 8.0f, 15.0f}) {
                        for (const f32 tilt : {-50.0f, -20.0f, 20.0f, 50.0f}) {
                            const f32 z = all.next_lane();
                            (void)add_slab(f, kind, {2.0f, -0.2f, z}, {2.0f, 0.2f, 1.5f});
                            const auto plank = throw_load(f, load::PLANK, {x, 1.1f, z}, {0.0f, -fall, 0.0f}, tilt,
                              physics::rigid_body_flags::CONTINUOUS_COLLISION, {0.4f, 0.0f});
                            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(plank)).angularVelocity
                              = {0.0f, 0.0f, spin};
                            all.add(plank, "at", x, "falls at", fall, "spins at", spin, "tilt", tilt);
                        }
                    }
                }
            }
            // One that has gone over the end can swing back under the platform.
            return all;
        }, [](const math::transform &pose) { return pose.position.y > 0.15f; });
    }

    TEST_CASE("one_way - a spinning continuous crate and plank land on a sheet as with One Way off") {
        core::jobs::job_system jobs = {};
        const loaded_mesh thin(sheet(8, 0.5f, [](f32, f32) { return 0.0f; }));
        struct start {
            load kind = load::CRATE;
            math::vec3 position = {};
            math::vec3 velocity = {};
            f32 tilt = 0.0f;
            f32 spin = 0.0f;
        };
        // Jolt sweeps such a body in a straight line, without its turning, and has already moved it by then.
        const std::array<start, 2> starts = {{
          {load::PLANK, {0.32076967f, 0.9125489f, 0.0f}, {-1.719595f, -4.8343315f, 0.0f}, -17.031296f, 14.895975f},
          {load::CRATE, {-0.412921f, 1.09114f, 0.0f}, {0.728904f, -4.53736f, 0.0f}, -51.0188f, 12.5276f}
        }};
        same_paths(jobs, deck::PLAIN, 30, true, [&](physics_fixture &f, deck kind) {
            test_scene all = {};
            for (const auto &from : starts) {
                for (u32 copy = 0; copy < 16; ++copy) {
                    const math::vec3 lane(0.0f, 0.0f, all.next_lane());
                    add_mesh(f, kind, thin, lane);
                    const auto actor = throw_load(f, from.kind, from.position + lane, from.velocity, from.tilt,
                      physics::rigid_body_flags::CONTINUOUS_COLLISION, {0.4f, 0.0f});
                    CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(actor)).angularVelocity
                      = {0.0f, 0.0f, from.spin};
                    all.add(actor, "body", static_cast<int>(from.kind), "copy", copy);
                }
            }
            return all;
        }, [](const math::transform &pose) { return pose.position.y > 0.0f; });
    }

    TEST_CASE("one_way - neither the order of creation nor jobs nor a cleared cache changes a path [parallel]") {
        // Crates that land on tiles, balls that come up through them, and crates thrown in from beside. The tiles
        // are level: at a lip the order alone moves a landing crate by a millimetre, also with One Way off.
        const auto trace = [](core::jobs::job_system &jobs, bool reversed, bool cleared) {
            physics_fixture f(jobs);
            (void)add_tiles(f, deck::ONE_WAY, true, 50, 1.0f, {-2.0f, 0.0f, 0.0f}, [](u32) { return 0.0f; });
            const auto far = f.spawn_box(math::vec3(0.0f, -50.0f, 0.0f), physics::motion_type::STATIC);
            std::vector<ecs::entity> actors(30);
            for (u32 i = 0; i < 30; ++i) {
                const u32 which = reversed ? 29 - i : i;
                const f32 x = 1.5f * static_cast<f32>(which);    // out of each other's reach
                actors[which] = which % 3 == 0
                  ? throw_load(f, load::SMALL_CRATE, {x, 0.6f, 0.0f}, {1.0f, -1.0f, 0.0f}, 0.0f, {}, {0.4f, 0.0f})
                  : which % 3 == 1 ? throw_load(f, load::BALL, {x, -0.9f, 0.0f}, {0.0f, 7.0f, 0.0f})
                  : throw_load(f, load::SMALL_CRATE, {x, -0.2f, -2.0f}, {0.0f, 0.0f, 3.0f});
            }
            std::vector<math::vec3> path = {};
            for (u32 step = 0; step < 50; ++step) {
                if (cleared) {
                    for (const auto actor : actors) {
                        REQUIRE(f.physics.ignore_collision(actor, far, step % 2 == 0));
                    }
                }
                f.run_step();
                for (const auto actor : actors) {
                    path.push_back(f.position_of(actor));
                }
            }
            return path;
        };
        core::jobs::job_system single = {};
        const auto expected = trace(single, false, false);
        const auto compare = [&](const std::vector<math::vec3> &actual, const std::string &name) {
            f32 worst = 0.0f;
            for (usize i = 0; i < expected.size(); ++i) {
                worst = std::max(worst, glm::length(expected[i] - actual[i]));
            }
            CHECK_MESSAGE(worst <= CLOSE, name, " off by ", worst);
        };
        compare(trace(single, true, false), "reversed");
        compare(trace(single, false, true), "cleared");
        for (const u32 workers : {1u, 8u}) {
            core::jobs::job_system jobs = {};
            core::jobs::job_system_desc desc = {};
            desc.workerCount = workers;
            REQUIRE(jobs.start(desc).has_value());
            compare(trace(jobs, false, false), workers == 1 ? "one worker" : "eight workers");
            jobs.stop();
        }
    }
}
