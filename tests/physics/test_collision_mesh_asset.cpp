#include "conjure/testing/assert_capture.h"
#include "conjure/testing/doctest.h"
#include "conjure/testing/log_capture.h"
#include "drawn_poses.h"
#include "physics_test_fixture.h"

#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_slot.h"
#include "conjure/assets/asset_source.h"
#include "conjure/assets/asset_type_registry.h"
#include "conjure/assets/assets_error.h"
#include "conjure/assets/cooked_blob.h"
#include "conjure/core/json/document.h"
#include "conjure/core/math/ray.h"
#include "conjure/core/math/transform.h"
#include "conjure/core/vfs/memory_file_system.h"
#include "conjure/physics/character_controller.h"
#include "conjure/physics/collision_mesh_asset.h"
#include "conjure/physics/components.h"
#include "conjure/physics/physics_error.h"
#include "conjure/physics/queries.h"
#include "conjure/physics/register.h"
#include "conjure/scene/components.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

using namespace conjure;
using namespace physics_test;

namespace {

    [[nodiscard]] std::vector<std::byte> bytes_of(std::string_view text) {
        const std::byte *begin = reinterpret_cast<const std::byte *>(text.data());
        return std::vector<std::byte>(begin, begin + text.size());
    }

    void append_u32(std::vector<std::byte> &out, u32 value) {
        for (u32 shift = 0; shift < 32; shift += 8) {
            out.push_back(static_cast<std::byte>((value >> shift) & 0xFFu));
        }
    }

    void append_f32(std::vector<std::byte> &out, f32 value) {
        u32 bits = 0;
        std::memcpy(&bits, &value, sizeof(bits));
        append_u32(out, bits);
    }

    /// <summary>
    /// A ramp: a 4 x 2 quad (two triangles) in the x-z plane. Positions are authored flat and the glTF
    /// node rotates them 30 degrees about z and lifts them, so importing bakes a node transform.
    /// </summary>
    struct ramp_source {
        std::vector<std::byte> glb = {};
        u32 vertexCount = 4;
        u32 indexCount = 6;
    };

    /// <summary>
    /// A run of the ramp's six stored indices that one triangle primitive reads.
    /// </summary>
    struct index_range {
        u32 first = 0;
        u32 count = 6;
    };

    /// <summary>
    /// What a test changes in the ramp document: the transform members of its node (empty for the
    /// default 30 degree rotation about z and 1 m lift), the POSITION count it declares (four are stored)
    /// and one triangle primitive per index range, all sharing the POSITION accessor.
    /// </summary>
    struct ramp_layout {
        std::string nodeTransform = {};
        u32 positionCount = 4;
        std::vector<index_range> primitives = {index_range{}};
    };

    /// <summary>
    /// Builds a minimal binary glTF (one mesh, one node with a rotation and translation) in memory.
    /// </summary>
    [[nodiscard]] ramp_source make_ramp_glb(const ramp_layout &layout = {}) {
        const std::array<math::vec3, 4> positions = {
            math::vec3(-2.0f, 0.0f, -1.0f),
            math::vec3(2.0f, 0.0f, -1.0f),
            math::vec3(2.0f, 0.0f, 1.0f),
            math::vec3(-2.0f, 0.0f, 1.0f),
        };
        const std::array<u16, 6> indices = {0, 2, 1, 0, 3, 2};

        std::vector<std::byte> bin = {};
        for (const math::vec3 &position : positions) {
            append_f32(bin, position.x);
            append_f32(bin, position.y);
            append_f32(bin, position.z);
        }
        const u32 indexOffset = static_cast<u32>(bin.size());
        for (const u16 index : indices) {
            bin.push_back(static_cast<std::byte>(index & 0xFFu));
            bin.push_back(static_cast<std::byte>(index >> 8));
        }
        while (bin.size() % 4 != 0) {
            bin.push_back(std::byte{0});
        }

        std::string nodeTransform = layout.nodeTransform;
        if (nodeTransform.empty()) {
            // 30 degrees about z: quaternion (x, y, z, w) = (0, 0, sin 15, cos 15), plus a lift of 1 m.
            const f32 half = math::radians(15.0f);
            const std::string rotation = std::to_string(std::sin(half)) + "," + std::to_string(std::cos(half));
            nodeTransform = R"("rotation":[0,0,)" + rotation + R"(],"translation":[0,1,0])";
        }
        std::string primitives = {};
        std::string indexAccessors = {};
        for (usize index = 0; index < layout.primitives.size(); ++index) {
            const index_range &range = layout.primitives[index];
            if (index > 0) {
                primitives += ",";
            }
            primitives += R"({"attributes":{"POSITION":0},"indices":)" + std::to_string(index + 1) + "}";
            indexAccessors += R"(,{"bufferView":1,"byteOffset":)" + std::to_string(range.first * 2)
              + R"(,"componentType":5123,"count":)" + std::to_string(range.count) + R"(,"type":"SCALAR"})";
        }
        const std::string json = std::string(R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],)")
          + R"("nodes":[{"mesh":0,)" + nodeTransform + "}],"
          + R"("meshes":[{"primitives":[)" + primitives + "]}],"
          + R"("accessors":[{"bufferView":0,"componentType":5126,"count":)" + std::to_string(layout.positionCount)
          + R"(,"type":"VEC3","min":[-2,0,-1],"max":[2,0,1]})" + indexAccessors + "],"
          + "\"bufferViews\":[{\"buffer\":0,\"byteOffset\":0,\"byteLength\":48},{\"buffer\":0,\"byteOffset\":"
          + std::to_string(indexOffset) + ",\"byteLength\":12}],"
          + "\"buffers\":[{\"byteLength\":" + std::to_string(bin.size()) + "}]}";
        std::vector<std::byte> jsonChunk = bytes_of(json);
        while (jsonChunk.size() % 4 != 0) {
            jsonChunk.push_back(std::byte{' '});
        }

        ramp_source source = {};
        std::vector<std::byte> &glb = source.glb;
        append_u32(glb, 0x46546C67u);   // "glTF"
        append_u32(glb, 2);
        append_u32(glb, static_cast<u32>(12 + 8 + jsonChunk.size() + 8 + bin.size()));
        append_u32(glb, static_cast<u32>(jsonChunk.size()));
        append_u32(glb, 0x4E4F534Au);   // "JSON"
        glb.insert(glb.end(), jsonChunk.begin(), jsonChunk.end());
        append_u32(glb, static_cast<u32>(bin.size()));
        append_u32(glb, 0x004E4942u);   // "BIN\0"
        glb.insert(glb.end(), bin.begin(), bin.end());
        return source;
    }

    /// <summary>
    /// A unit cube as OBJ text with quads, comments and relative indices.
    /// </summary>
    constexpr std::string_view HULL_OBJ = R"(# cube
v -0.5 -0.5 -0.5
v 0.5 -0.5 -0.5
v 0.5 0.5 -0.5
v -0.5 0.5 -0.5
v -0.5 -0.5 0.5
v 0.5 -0.5 0.5
v 0.5 0.5 0.5
v -0.5 0.5 0.5
vn 0 0 -1
f 1/1/1 2/2/1 3/3/1 4/4/1
f 5 8 7 6
f 1 5 6 2
f 2 6 7 3
f 3 7 8 4
f -4 -8 -5 -1
)";

    /// <summary>
    /// Runs the importer on bytes at 'assetPath' and returns the primary cooked payload.
    /// </summary>
    [[nodiscard]] core::result<assets::import_output> import_bytes(
      std::string_view assetPath,
      std::span<const std::byte> source,
      core::vfs::memory_file_system &fileSystem,
      const core::json::value &settings = {}
    ) {
        assets::asset_type_registry types = {};
        assets::importer_registry importers = {};
        CONJURE_REQUIRE_OK(physics::register_asset_types(types, importers));
        const assets::asset_importer *importer = importers.find(physics::COLLISION_MESH_IMPORTER_ID);
        REQUIRE(importer != nullptr);
        assets::sub_asset_table subAssets = {};
        const std::string filePath(assetPath.substr(assetPath.find("://") + 3));
        assets::import_context context(
          fileSystem,
          std::string(assetPath),
          "assets/" + filePath,
          source,
          settings,
          "windows",
          core::uuid(1, 1),
          subAssets,
          {}
        );
        return importer->import(context);
    }

    /// <summary>
    /// Publishes a mesh through a memory source and an asset manager, binding a ref to it.
    /// </summary>
    class loaded_mesh {
        public:
            core::jobs::job_system jobs = {};
            assets::memory_asset_source *source = nullptr;
            std::unique_ptr<assets::asset_manager> manager = nullptr;
            assets::asset_handle handle = {};
            core::uuid id = {};

        public:
            explicit loaded_mesh(
              const physics::collision_mesh_asset &mesh,
              core::uuid assetId = core::uuid(0x5EEDu, 0x7u)
            ) :
                id(assetId) {
                assets::asset_manager_desc desc = {};
                desc.jobs = &jobs;
                std::unique_ptr<assets::memory_asset_source> owned = std::make_unique<assets::memory_asset_source>();
                source = owned.get();
                desc.source = std::move(owned);
                manager = std::make_unique<assets::asset_manager>(std::move(desc));
                assets::importer_registry importers = {};
                CONJURE_REQUIRE_OK(physics::register_asset_types(manager->types(), importers));

                assets::cooked_blob_header header = {};
                header.type = assets::asset_type_traits<physics::collision_mesh_asset>::id();
                header.typeVersion = 1;
                header.importerVersion = 1;
                header.id = id;
                source->add(assets::make_cooked_blob(header, {}, mesh.to_payload()));
                const core::result<assets::asset_handle> loaded = manager->load_blocking(id);
                CONJURE_REQUIRE_OK(loaded);
                handle = loaded.value();
                REQUIRE(handle.state() == assets::asset_state::LOADED);
            }

            ~loaded_mesh() {
                handle.reset();
                manager->shutdown();
            }

            [[nodiscard]] assets::asset_ref<physics::collision_mesh_asset> ref() const {
                return handle.ref<physics::collision_mesh_asset>();
            }
    };

    [[nodiscard]] physics::collision_mesh_asset box_mesh(const math::vec3 &halfExtents) {
        std::vector<math::vec3> positions = {};
        for (u32 corner = 0; corner < 8; ++corner) {
            positions.push_back(math::vec3(
              (corner & 1) != 0 ? halfExtents.x : -halfExtents.x,
              (corner & 2) != 0 ? halfExtents.y : -halfExtents.y,
              (corner & 4) != 0 ? halfExtents.z : -halfExtents.z
            ));
        }
        const std::array<u32, 36> indices = {
            0, 2, 1, 1, 2, 3,  4, 5, 6, 5, 7, 6,  0, 1, 5, 0, 5, 4,
            2, 6, 7, 2, 7, 3,  0, 4, 6, 0, 6, 2,  1, 3, 7, 1, 7, 5,
        };
        const core::result<physics::collision_mesh_asset> mesh = physics::collision_mesh_asset::from_geometry(
          positions,
          indices
        );
        REQUIRE(mesh.has_value());
        return mesh.value();
    }

    /// <summary>
    /// One triangle so thin that it loads as a collision mesh while Jolt refuses to build its convex hull at
    /// radius 0: the two checks round its area differently. An asset that loads and makes no hull.
    /// </summary>
    [[nodiscard]] physics::collision_mesh_asset sliver_mesh() {
        const std::array<math::vec3, 3> positions = {
            math::vec3(0.000163571531f, 0.000935553864f, -0.000869695155f),
            math::vec3(0.000423031102f, 0.000920262886f, -0.000313848868f),
            math::vec3(-0.000801608781f, 0.000677780015f, 0.000877513201f),
        };
        const std::array<u32, 3> indices = {0, 1, 2};
        const core::result<physics::collision_mesh_asset> mesh = physics::collision_mesh_asset::from_geometry(
          positions,
          indices
        );
        REQUIRE(mesh.has_value());
        return mesh.value();
    }

    // Keep the approach vertical, turning each authored solid side upward. Both actors cross
    // from behind, land, and lose support on a live edit of that collider alone.
    template <typename Collider>
    void exercise_faces(core::jobs::job_system &jobs, Collider collider) {
        using face = physics::one_way_face;
        struct direction {
            face side;
            face opposite;
            f32 degrees;
            math::vec3 axis;
        };
        const math::vec3 x(1.0f, 0.0f, 0.0f);
        const math::vec3 z(0.0f, 0.0f, 1.0f);
        const std::array<direction, 6> table = {{
            {face::UP, face::DOWN, 0.0f, z}, {face::DOWN, face::UP, 180.0f, z},
            {face::RIGHT, face::LEFT, 90.0f, z}, {face::LEFT, face::RIGHT, -90.0f, z},
            {face::FORWARD, face::BACK, 90.0f, x}, {face::BACK, face::FORWARD, -90.0f, x}
        }};
        for (const auto &row : table) {
            CAPTURE(static_cast<int>(row.side));
            physics_fixture f(jobs);
            collider.oneWay = row.side;
            const auto deck = [&](f32 lane) {
                const auto platform = f.create_at(math::vec3(lane, 0.0f, 0.0f));
                auto &local = CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::local_transform>(platform));
                local.rotation = glm::angleAxis(math::radians(row.degrees), row.axis);
                CONJURE_REQUIRE_OK(f.world.add<Collider>(platform, collider));
                return platform;
            };
            const auto a = deck(-3.0f);
            const auto b = deck(3.0f);
            const auto load = f.spawn_sphere(math::vec3(-3.0f, -2.0f, 0.0f));
            auto &body = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(load));
            body.flags |= physics::rigid_body_flags::LOCK_TRANSLATION_X | physics::rigid_body_flags::LOCK_TRANSLATION_Z;
            body.linearVelocity.y = 12.0f;
            physics::character_controller player = {};
            player.velocity.y = 12.0f;
            const auto actor = f.spawn_character(math::vec3(3.0f, -3.5f, 0.0f), player);
            f.run_steps(45);
            REQUIRE(f.position_of(load).y > 1.6f);
            REQUIRE(f.position_of(actor).y > 1.0f);
            f.run_steps(115);
            CHECK(f.position_of(load).y > 0.9f);
            CHECK(f.position_of(load).y < 1.6f);
            CHECK(CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::character_controller>(actor)).groundEntity == b);
            CONJURE_REQUIRE_NOT_NULL(f.world.get<Collider>(a)).oneWay = row.opposite;
            CONJURE_REQUIRE_NOT_NULL(f.world.get<Collider>(b)).oneWay = row.opposite;
            f.run_steps(55);
            CHECK(f.position_of(load).y < -1.5f);
            CHECK(f.position_of(actor).y < -1.5f);
        }
    }

    [[nodiscard]] physics::collision_mesh_asset grid_mesh(f32 slope) {
        std::vector<math::vec3> points = {};
        std::vector<u32> indices = {};
        const auto turn = glm::angleAxis(math::radians(slope), math::vec3(0.0f, 0.0f, 1.0f));
        for (u32 x = 0; x <= 48; ++x) {
            for (u32 z = 0; z <= 12; ++z) {
                points.push_back(turn * math::vec3(0.5f * static_cast<f32>(x) - 10.0f, 0.0f,
                  0.5f * static_cast<f32>(z) - 3.0f));
                if (x != 0 && z != 0) {
                    const u32 a = x * 13 + z - 14;
                    indices.insert(indices.end(), {a, a + 1, a + 14, a, a + 14, a + 13});
                }
            }
        }
        const auto mesh = physics::collision_mesh_asset::from_geometry(points, indices);
        CONJURE_REQUIRE_OK(mesh);
        return mesh.value();
    }

    // One winding and shared edges, including the optional step halfway along X.
    physics::collision_mesh_asset test_deck(u32 density, f32 kerb = 0.0f) {
        std::vector<math::vec3> points = {};
        std::vector<u32> indices = {};
        const u32 width = 2 * density;
        const auto strip = [&](u32 start, f32 y) {
            const auto first = static_cast<u32>(points.size());
            for (u32 x = 0; x <= 3 * density; ++x) {
                for (u32 z = 0; z <= width; ++z) {
                    const f32 scale = 1.0f / static_cast<f32>(density);
                    points.emplace_back(static_cast<f32>(start + x) * scale, y, static_cast<f32>(z) * scale);
                    if (x != 0 && z != 0) {
                        const u32 a = first + (x - 1) * (width + 1) + z - 1;
                        indices.insert(indices.end(), {a, a + 1, a + width + 2, a, a + width + 2, a + width + 1});
                    }
                }
            }
        };
        strip(0, 0.0f);
        strip(3 * density, kerb);
        auto result = physics::collision_mesh_asset::from_geometry(points, indices);
        CONJURE_REQUIRE_OK(result);
        return std::move(result).value();
    }

    // Ten independent trials of each actor per world. Every trial has its own lane and a reproducible seed.
    enum class approach { LAND, SLIDE, BELOW, SIDE };

    void platform_lane(physics_fixture &f, u32 deck, const loaded_mesh &mesh, f32 z, bool enabled) {
        const auto side = enabled ? physics::one_way_face::UP : physics::one_way_face::OFF;
        if (deck != 0 && deck != 3) {
            const auto base = f.create_at(math::vec3(0.0f, 0.0f, z));
            physics::mesh_collider surface = {};
            surface.mesh = mesh.ref();
            surface.oneWay = side;
            CONJURE_REQUIRE_OK(f.world.add<physics::mesh_collider>(base, surface));
            return;
        }
        const auto root = f.create_at(math::vec3(0.0f));
        if (deck == 3) {
            physics::rigid_body body = {};
            body.motionType = physics::motion_type::STATIC;
            CONJURE_REQUIRE_OK(f.world.add<physics::rigid_body>(root, body));
        }
        for (u32 tile = 0; tile < 6; ++tile) {
            const auto child = f.create_at(math::vec3(static_cast<f32>(tile) + 0.5f, -0.1f, z + 1.0f));
            if (deck == 3) {
                CONJURE_REQUIRE_OK(f.world.add<scene::parent>(child, scene::parent{root}));
            }
            physics::box_collider surface = {};
            surface.oneWay = side;
            surface.halfExtents = math::vec3(0.5f, 0.1f, 1.0f);
            CONJURE_REQUIRE_OK(f.world.add<physics::box_collider>(child, surface));
        }
    }

    ecs::entity trial_actor(physics_fixture &f, u32 kind, math::vec3 feet, const math::vec3 &velocity) {
        if (kind == 3) {
            physics::character_controller player = {};
            player.velocity = velocity;
            return f.spawn_character(feet, player);
        }
        constexpr f32 HEIGHTS[] = {0.5f, 0.3f, 1.0f};
        feet.y += HEIGHTS[kind];
        ecs::entity actor = {};
        if (kind == 0) {
            actor = f.spawn_box(feet);
        } else if (kind == 1) {
            actor = f.spawn_sphere(feet, 0.3f);
        } else {
            actor = f.create_at(feet);
            CONJURE_REQUIRE_OK(f.world.add<physics::rigid_body>(actor));
            CONJURE_REQUIRE_OK(f.world.add<physics::capsule_collider>(actor));
        }
        auto &body = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(actor));
        body.linearVelocity = velocity;
        body.flags |= physics::rigid_body_flags::LOCK_ROTATION;
        const physics::physics_material smooth{0.0f, 0.0f};
        CONJURE_REQUIRE_OK(f.world.add<physics::physics_material>(actor, smooth));
        return actor;
    }

    constexpr u32 LANES = 40;
    constexpr u32 FRAMES = 24;
    using trial_path = std::array<math::vec3, FRAMES>;

    std::vector<trial_path> trace_trials(
      core::jobs::job_system &jobs, const loaded_mesh &grid, u32 deck, approach way, u32 seed, bool enabled
    ) {
        const bool solid = way == approach::LAND || way == approach::SLIDE;
        auto settings = test_settings();
        if (!solid) {
            settings.gravity = math::vec3(0.0f);
        }
        physics_fixture f(jobs, settings);
        std::array<ecs::entity, LANES> actors = {};
        for (u32 lane = 0; lane < LANES; ++lane) {
            const f32 z = 4.0f * static_cast<f32>(lane);
            if (enabled || solid) {
                platform_lane(f, deck, grid, z, enabled);
            }
            u32 bits = seed + lane;
            const auto random = [&]() {
                bits = bits * 1664525u + 1013904223u;
                return static_cast<f32>(bits >> 8u) / 16777216.0f;
            };
            const f32 offset = (static_cast<f32>(lane / 4) + random()) / 10.0f;
            const f32 x = 1.0f + offset / static_cast<f32>(std::max(1u, deck));
            math::vec3 feet(x, 0.0f, z + 0.6f + random() * 0.8f);
            math::vec3 velocity(1.0f + 2.0f * static_cast<f32>((lane / 4) % 3), 0.0f, 0.0f);
            if (way == approach::BELOW) {
                feet.y = -2.3f - random() * 0.1f;
                velocity.y = 8.0f;
            } else if (way == approach::SIDE) {
                feet.y = -0.08f - random() * 0.19f;
                feet.z = z - 0.55f - random() * 0.1f;
                velocity = math::vec3(0.0f, 0.0f, 9.0f);
            } else if (way == approach::LAND) {
                feet.y = 0.12f + random() * 0.45f;
                velocity.y = -3.0f;
            }
            actors[lane] = trial_actor(f, lane % 4, feet, velocity);
        }
        std::vector<trial_path> paths(LANES);
        for (u32 step = 0; step < FRAMES; ++step) {
            f.run_step();
            for (u32 lane = 0; lane < LANES; ++lane) {
                paths[lane][step] = f.position_of(actors[lane]);
            }
        }
        return paths;
    }

    // A single shelf or a pair with either winding on the upper level.
    [[nodiscard]] physics::collision_mesh_asset shelf_mesh(bool overhang, f32 height = 0.9f, bool rack = false) {
        std::vector<math::vec3> points = {};
        std::vector<u32> indices = {};
        for (const f32 y : {0.0f, height}) {
            points.emplace_back(-10.0f, y, -5.0f);
            points.emplace_back(-10.0f, y, 5.0f);
            points.emplace_back(10.0f, y, 5.0f);
            points.emplace_back(10.0f, y, -5.0f);
        }
        indices = {0, 1, 2, 0, 2, 3};
        if (rack) {
            indices.insert(indices.end(), {4, 5, 6, 4, 6, 7});
        } else if (overhang) {
            indices.insert(indices.end(), {4, 6, 5, 4, 7, 6});
        } else {
            points.resize(4);
        }
        const auto mesh = physics::collision_mesh_asset::from_geometry(points, indices);
        CONJURE_REQUIRE_OK(mesh);
        return mesh.value();
    }

    ecs::entity add_walkway(physics_fixture &f, const loaded_mesh &asset, f32 angle = 0.0f) {
        const auto floor = f.create_at(math::vec3(0.0f));
        auto &local = CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::local_transform>(floor));
        local.rotation = glm::angleAxis(math::radians(angle), math::vec3(0.0f, 0.0f, 1.0f));
        physics::mesh_collider mesh = {};
        mesh.mesh = asset.ref();
        mesh.oneWay = physics::one_way_face::UP;
        CONJURE_REQUIRE_OK(f.world.add<physics::mesh_collider>(floor, mesh));
        return floor;
    }
}

TEST_SUITE("physics/collision_mesh_asset") {

    TEST_CASE("one_way - seeded paths match solid landings and unobstructed crossings within a millimetre") {
        core::jobs::job_system jobs = {};
        // Tiles, meshes with 1, 0.5, and 0.1 m cells, and the same tiles joined to one body.
        for (const u32 deck : {0u, 1u, 2u, 10u, 3u}) {
            CAPTURE(deck);
            const loaded_mesh grid(test_deck(std::max(1u, deck)));
            for (const auto way : {approach::LAND, approach::SLIDE, approach::BELOW, approach::SIDE}) {
                const auto route = static_cast<u32>(way);
                CAPTURE(route);
                const u32 seed = 0x466000u + deck * 1024u + route * LANES;
                const auto expected = trace_trials(jobs, grid, deck, way, seed, false);
                const auto actual = trace_trials(jobs, grid, deck, way, seed, true);
                for (u32 lane = 0; lane < LANES; ++lane) {
                    for (u32 step = 0; step < FRAMES; ++step) {
                        const f32 distance = glm::length(expected[lane][step] - actual[lane][step]);
                        REQUIRE_MESSAGE(distance <= 0.001f, "seed ", seed + lane, " actor ", lane % 4,
                          " step ", step, " delta ", distance);
                    }
                }
            }
        }
    }

    TEST_CASE("one_way - moving balls and crates drop through nearby triangles on the same floor") {
        core::jobs::job_system jobs = {};
        for (const u32 density : {2u, 10u}) {
            const loaded_mesh mesh(test_deck(density));
            for (const f32 speed : {2.0f, 5.0f}) {
                physics_fixture f(jobs);
                std::vector<ecs::entity> actors = {};
                for (u32 lane = 0; lane < 12; ++lane) {
                    const f32 z = static_cast<f32>(lane) * 4.0f;
                    platform_lane(f, density, mesh, z, true);
                    const f32 x = 2.0f - speed * 8.0f * STEP - 0.01f * static_cast<f32>(lane / 2);
                    actors.push_back(trial_actor(f, lane % 2, {x, 0.0f, z + 1.0f}, {speed, 0.0f, 0.0f}));
                }
                f.run_steps(8);
                for (const auto actor : actors) {
                    math::ray ray = {};
                    ray.origin = f.position_of(actor);
                    ray.direction = math::vec3(0.0f, -1.0f, 0.0f);
                    physics::query_filter filter = {};
                    filter.ignore = actor;
                    const auto floor = f.physics.raycast(ray, 1.0f, filter);
                    REQUIRE(floor.has_value());
                    REQUIRE(f.physics.drop_through(actor, floor->entity));
                }
                f.run_steps(60);
                for (const auto actor : actors) {
                    CHECK(f.position_of(actor).y < -2.0f);
                }
            }
        }
    }

    TEST_CASE("one_way - a kerb met in the landing step cannot open the mesh underneath") {
        core::jobs::job_system jobs = {};
        for (const f32 lip : {0.01f, 0.03f, 0.04f}) {
            const loaded_mesh mesh(test_deck(2, lip));
            for (const f32 speed : {3.0f, 8.0f, 12.0f}) {
                const auto landing = [&](bool enabled) {
                    physics_fixture f(jobs);
                    platform_lane(f, 2, mesh, 0.0f, enabled);
                    const auto box = trial_actor(f, 0, {2.49f - speed * STEP, 0.06f, 1.0f}, {speed, -4.0f, 0.0f});
                    f.run_steps(4);
                    return f.position_of(box).y;
                };
                const f32 solid = landing(false);
                CHECK(solid > 0.45f);
                CHECK(std::abs(landing(true) - solid) <= 0.001f);
            }
        }
    }

    TEST_CASE("one_way - crossing twenty offsets in a grid cell never catches the side of a crate") {
        core::jobs::job_system jobs = {};
        for (const u32 density : {1u, 2u, 10u}) {
            const loaded_mesh mesh(test_deck(density));
            auto settings = test_settings();
            settings.gravity = math::vec3(0.0f);
            physics_fixture f(jobs, settings);
            std::vector<ecs::entity> boxes = {};
            for (u32 lane = 0; lane < 20; ++lane) {
                const f32 z = static_cast<f32>(lane) * 4.0f;
                platform_lane(f, density, mesh, z, true);
                const f32 offset = (0.013f + static_cast<f32>(lane) * 0.05f) / static_cast<f32>(density);
                const auto crate = trial_actor(f, 0, {1.0f + offset, -1.1f, z + 1.013f}, {0.0f, 4.0f, 0.0f});
                CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(crate)).linearDamping = 0.0f;
                boxes.push_back(crate);
            }
            for (u32 step = 1; step <= 20; ++step) {
                f.run_step();
                for (const auto crate : boxes) {
                    CHECK(std::abs(f.position_of(crate).y - (4.0f * STEP * static_cast<f32>(step) - 0.6f)) <= 0.001f);
                }
            }
        }
    }

    TEST_CASE("queries - a grid contributes one sweep hit and leaves room for the floor below") {
        const loaded_mesh grid(grid_mesh(0.0f));
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto first = add_walkway(f, grid);
        const auto second = f.spawn_box(math::vec3(0.0f, -2.0f, 0.0f), physics::motion_type::STATIC);
        f.run_step();
        math::transform start = {};
        start.position.y = 2.0f;
        const physics::sphere_shape_desc shape{0.8f};
        const math::vec3 down(0.0f, -1.0f, 0.0f);
        std::array<physics::shape_cast_hit, 2> hits = {};
        REQUIRE(f.physics.shape_cast_all(shape, start, down, 6.0f, hits) == 2);
        CHECK(hits[0].entity == first);
        CHECK(hits[1].entity == second);
        CHECK(std::abs(hits[0].distance - 1.2f) < 0.005f);
    }

    TEST_CASE("one_way - every face on every collider passes lands and changes live [parallel]") {
        const loaded_mesh cube(box_mesh(math::vec3(0.5f)));
        for_each_job_mode([&](core::jobs::job_system &jobs) {
            INFO("Box");
            exercise_faces(jobs, physics::box_collider{});
            INFO("Sphere");
            exercise_faces(jobs, physics::sphere_collider{});
            INFO("Capsule");
            exercise_faces(jobs, physics::capsule_collider{});
            INFO("Convex");
            physics::convex_collider hull = {};
            hull.mesh = cube.ref();
            exercise_faces(jobs, hull);
            INFO("Mesh");
            physics::mesh_collider mesh = {};
            mesh.mesh = cube.ref();
            exercise_faces(jobs, mesh);
        });
    }

    TEST_CASE("one_way - a slanted mesh edge and a half metre grid keep a sideways landing") {
        const loaded_mesh grid(grid_mesh(0.0f));
        core::jobs::job_system jobs = {};
        for (const f32 speed : {0.0f, 3.0f, 8.0f, 12.0f}) {
            for (const f32 x : {-2.0f, -2.07f, -2.14f}) {
                CAPTURE(speed);
                CAPTURE(x);
                const auto trace = [&](bool enabled) {
                    physics_fixture f(jobs);
                    const auto floor = add_walkway(f, grid);
                    if (!enabled) {
                        auto &surface = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::mesh_collider>(floor));
                        surface.oneWay = physics::one_way_face::OFF;
                    }
                    const auto box = f.spawn_box(math::vec3(x, 1.8f, 0.0f));
                    const auto ball = f.spawn_sphere(math::vec3(x, 1.8f, -2.0f));
                    const auto pill = f.create_at(math::vec3(x, 2.3f, 2.0f));
                    CONJURE_REQUIRE_OK(f.world.add<physics::capsule_collider>(pill));
                    CONJURE_REQUIRE_OK(f.world.add<physics::rigid_body>(pill));
                    for (const auto actor : {box, ball, pill}) {
                        auto &body = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(actor));
                        body.linearVelocity.x = speed;
                        body.flags |= physics::rigid_body_flags::LOCK_ROTATION;
                        const physics::physics_material material{0.0f, 0.0f};
                        CONJURE_REQUIRE_OK(f.world.add<physics::physics_material>(actor, material));
                    }
                    std::vector<math::vec3> positions = {};
                    for (u32 i = 0; i < 64; ++i) {
                        f.run_step();
                        for (const auto actor : {box, ball, pill}) {
                            positions.push_back(f.position_of(actor));
                        }
                    }
                    return positions;
                };
                const auto plain = trace(false);
                const auto passing = trace(true);
                for (usize i = 0; i < plain.size(); ++i) {
                    REQUIRE(glm::length(plain[i] - passing[i]) <= 0.001f);
                    REQUIRE(passing[i].y > 0.35f);
                }
            }
        }
    }

    TEST_CASE("one_way - a sideways crossing reverses four centimetres inside the grid without a kick") {
        const loaded_mesh grid(grid_mesh(0.0f));
        core::jobs::job_system jobs = {};
        for (const f32 speed : {3.0f, 5.0f}) {
            const auto trace = [&](bool enabled) {
                physics_fixture f(jobs);
                if (enabled) {
                    (void)add_walkway(f, grid);
                }
                const auto box = f.spawn_box(math::vec3(-3.0f, -0.74f, -2.0f));
                const auto ball = f.spawn_sphere(math::vec3(-3.0f, -0.74f, 0.0f));
                const auto actor = f.spawn_character(math::vec3(-3.0f, -1.24f, 2.0f));
                auto &player = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::character_controller>(actor));
                player.flags = physics::character_flags::NONE;
                player.velocity = math::vec3(speed, 4.0f, 0.0f);
                for (const auto load : {box, ball}) {
                    auto &body = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(load));
                    body.gravityFactor = 0.0f;
                    body.linearDamping = 0.0f;
                    body.linearVelocity = player.velocity;
                }
                std::vector<math::vec3> positions = {};
                for (u32 i = 0; i < 42; ++i) {
                    if (i == 18) {
                        REQUIRE(std::abs(f.position_of(box).y - 0.46f) < 0.001f);
                        REQUIRE(std::abs(f.position_of(actor).y + 0.04f) < 0.001f);
                        const math::vec3 reverse(speed, -4.0f, 0.0f);
                        CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(box, reverse));
                        CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(ball, reverse));
                        CONJURE_REQUIRE_OK(f.physics.character_move(actor, reverse));
                    }
                    f.run_step();
                    for (const auto load : {box, ball, actor}) {
                        positions.push_back(f.position_of(load));
                    }
                }
                return positions;
            };
            const auto empty = trace(false);
            const auto deck = trace(true);
            for (usize i = 0; i < empty.size(); ++i) {
                REQUIRE(glm::length(deck[i] - empty[i]) <= 0.001f);
            }
        }
    }

    TEST_CASE("one_way - a triangle passage survives a change of compound prefix") {
        const loaded_mesh grid(grid_mesh(0.0f));
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto base = f.create_at(math::vec3(0.0f));
        physics::rigid_body fixed = {};
        fixed.motionType = physics::motion_type::KINEMATIC;
        CONJURE_REQUIRE_OK(f.world.add<physics::rigid_body>(base, fixed));
        const auto sibling = f.create_at(math::vec3(20.0f, 0.0f, 0.0f));
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(sibling, scene::parent{base}));
        CONJURE_REQUIRE_OK(f.world.add<physics::box_collider>(sibling));
        const auto deck = add_walkway(f, grid);
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(deck, scene::parent{base}));
        const auto load = f.spawn_box(math::vec3(0.25f, -0.74f, 0.25f));
        auto &body = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(load));
        body.gravityFactor = 0.0f;
        body.linearDamping = 0.0f;
        body.linearVelocity.y = 4.0f;
        f.run_steps(18);
        REQUIRE(f.physics.has_body(base));
        REQUIRE(std::abs(f.position_of(load).y - 0.46f) < 0.001f);
        CONJURE_REQUIRE_OK(f.world.destroy_entity(sibling));
        CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(load, math::vec3(0.0f, -4.0f, 0.0f)));
        f.run_steps(30);
        CHECK(f.position_of(load).y < -1.0f);
    }

    TEST_CASE("one_way - a frictionless uphill impact stays on the actual mesh slope") {
        const loaded_mesh ramp(grid_mesh(30.0f));
        core::jobs::job_system jobs = {};
        for (const f32 x : {-1.0f, -1.07f, -1.14f}) {
            CAPTURE(x);
            auto settings = test_settings();
            settings.penetrationSlop = 0.008f;
            physics_fixture f(jobs, settings);
            (void)add_walkway(f, ramp);
            const auto ball = f.spawn_sphere(math::vec3(x, 0.6f, 1.0f));
            CONJURE_REQUIRE_OK(f.world.add<physics::physics_material>(ball, physics::physics_material{0.0f, 0.0f}));
            CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(ball)).linearVelocity.x = 12.0f;
            f.run_steps(30);
            const auto here = f.position_of(ball);
            CHECK(here.x > 2.0f);
            CHECK(std::abs(0.8660254f * here.y - 0.5f * here.x - 0.5f) < 0.04f);
        }
    }

    TEST_CASE("one_way - a reversal above a single sided mesh stays inside the passage") {
        const loaded_mesh sheet(shelf_mesh(false));
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        (void)add_walkway(f, sheet);
        const auto box = f.spawn_box(math::vec3(0.0f, -0.74f, 1.5f));
        auto &body = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(box));
        body.gravityFactor = 0.0f;
        body.linearVelocity.y = 4.0f;
        body.linearDamping = 0.0f;
        f.run_steps(18);
        REQUIRE(std::abs(f.position_of(box).y - 0.46f) < 0.001f);
        CONJURE_REQUIRE_OK(f.physics.set_linear_velocity(box, math::vec3(0.0f, -4.0f, 0.0f)));
        f.run_steps(60);
        CHECK(f.position_of(box).y < -0.6f);
    }

    TEST_CASE("one_way - the underside of an overhang cannot turn off the floor of the same mesh") {
        const loaded_mesh room(shelf_mesh(true));
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        (void)add_walkway(f, room);
        const auto ball = f.spawn_sphere(math::vec3(-1.0f, 0.5f, 0.0f));
        const auto player = f.spawn_character(math::vec3(1.0f, 0.0f, 0.0f));
        f.run_steps(90);
        CHECK(std::abs(f.position_of(ball).y - 0.5f) < 0.02f);
        CHECK(std::abs(f.position_of(player).y) < 0.03f);
    }

    TEST_CASE("one_way - a controller lands low on a mesh hill and stays supported running down") {
        const loaded_mesh ramp(grid_mesh(30.0f));
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto floor = add_walkway(f, ramp);
        physics::character_controller controller = {};
        controller.velocity.y = -12.0f;
        const auto runner = f.spawn_character(math::vec3(0.0f, 1.0f, 1.0f), controller);
        for (u32 i = 0; i < 8; ++i) {
            f.run_step();
            CHECK(f.position_of(runner).y >= -0.005f);
        }
        for (u32 i = 0; i < 48; ++i) {
            CONJURE_REQUIRE_OK(f.physics.character_move(runner, math::vec3(-5.0f, 0.0f, 0.0f)));
            f.run_step();
            REQUIRE(CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::character_controller>(runner)).groundEntity == floor);
        }
        CHECK(f.position_of(runner).y < -1.8f);
    }

    TEST_CASE("one_way - a drop stops at the next shelf on either one mesh or two") {
        const loaded_mesh rack(shelf_mesh(false, 1.0f, true));
        const loaded_mesh shelf(shelf_mesh(false));
        core::jobs::job_system jobs = {};
        for (const bool separate : {false, true}) {
            physics_fixture f(jobs);
            const auto deck = add_walkway(f, separate ? shelf : rack);
            if (separate) {
                CONJURE_REQUIRE_NOT_NULL(f.world.get<scene::local_transform>(deck)).position.y = 1.0f;
                (void)add_walkway(f, shelf);
            }
            const auto player = f.spawn_character(math::vec3(0.0f, 1.1f, 0.0f));
            f.run_steps(15);
            REQUIRE(f.physics.drop_through(player, deck));
            f.run_steps(60);
            CHECK(std::abs(f.position_of(player).y) < 0.03f);
        }
    }

    TEST_CASE("one_way - walking down mesh stairs sticks to every lower tread") {
        std::vector<math::vec3> points = {};
        std::vector<u32> indices = {};
        for (u32 i = 0; i < 6; ++i) {
            const f32 x = static_cast<f32>(i);
            const f32 y = -0.12f * x;
            points.emplace_back(x, y, -2.0f);
            points.emplace_back(x, y, 2.0f);
            points.emplace_back(x + 1.0f, y, 2.0f);
            points.emplace_back(x + 1.0f, y, -2.0f);
            const u32 v = i * 4;
            indices.insert(indices.end(), {v, v + 1, v + 2, v, v + 2, v + 3});
        }
        const auto mesh = physics::collision_mesh_asset::from_geometry(points, indices);
        CONJURE_REQUIRE_OK(mesh);
        const loaded_mesh stairs(mesh.value());
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        (void)add_walkway(f, stairs);
        const auto player = f.spawn_character(math::vec3(0.4f, 0.0f, 0.5f));
        f.run_steps(5);
        for (u32 i = 0; i < 60; ++i) {
            CONJURE_REQUIRE_OK(f.physics.character_move(player, math::vec3(5.0f, 0.0f, 0.0f)));
            f.run_step();
            const auto &state = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::character_controller>(player));
            REQUIRE(state.ground == physics::ground_state::ON_GROUND);
        }
        CHECK(f.position_of(player).x > 4.5f);
        CHECK(f.position_of(player).y < -0.4f);
    }

    TEST_CASE("one_way - a controller following a convex slope keeps ground in both directions") {
        auto wedge = box_mesh(math::vec3(8.0f, 0.2f, 3.0f));
        std::vector<math::vec3> vertices(wedge.positions().begin(), wedge.positions().end());
        for (auto &vertex : vertices) {
            vertex.y = vertex.y > 0.0f ? vertex.x * 0.3639702f : -4.0f;
        }
        const auto geometry = physics::collision_mesh_asset::from_geometry(vertices, wedge.indices());
        CONJURE_REQUIRE_OK(geometry);
        const loaded_mesh slope(geometry.value());
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto floor = f.create_at(math::vec3(0.0f));
        physics::convex_collider hull = {};
        hull.mesh = slope.ref();
        hull.oneWay = physics::one_way_face::UP;
        CONJURE_REQUIRE_OK(f.world.add<physics::convex_collider>(floor, hull));
        const auto runner = f.spawn_character(math::vec3(0.0f, 0.3f, 0.0f));
        f.run_steps(20);
        for (const f32 speed : {5.0f, -5.0f}) {
            for (u32 i = 0; i < 45; ++i) {
                auto &state = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::character_controller>(runner));
                REQUIRE(state.ground == physics::ground_state::ON_GROUND);
                const auto normal = state.groundNormal;
                const math::vec3 tangent(normal.y, -normal.x, 0.0f);
                CONJURE_REQUIRE_OK(f.physics.character_move(runner, tangent * speed));
                f.run_step();
            }
        }
        CHECK(std::abs(f.position_of(runner).x) < 0.2f);
    }

    TEST_CASE("raycast_all - a ray inside a closed mesh finds the same inner wall as the closest ray") {
        const loaded_mesh room(box_mesh(math::vec3(2.0f)));
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto walls = f.create_at(math::vec3(0.0f));
        physics::mesh_collider mesh = {};
        mesh.mesh = room.ref();
        CONJURE_REQUIRE_OK(f.world.add<physics::mesh_collider>(walls, mesh));
        f.physics.push_transforms(STEP);
        const math::ray ray = {math::vec3(0.25f, 0.0f, 0.0f), math::vec3(0.0f, 0.0f, 1.0f)};
        const auto nearest = f.physics.raycast(ray, 4.0f);
        REQUIRE(nearest.has_value());
        REQUIRE(nearest->entity == walls);
        REQUIRE(nearest->distance == doctest::Approx(2.0f));
        std::array<physics::raycast_hit, 2> hits = {};
        REQUIRE(f.physics.raycast_all(ray, 4.0f, hits) == 1);
        CHECK(hits[0].entity == nearest->entity);
        CHECK(hits[0].part == walls);
        CHECK(hits[0].distance == doctest::Approx(nearest->distance));
        CHECK(hits[0].normal == nearest->normal);
    }

    TEST_CASE("raycast_all - a closed mesh keeps its nearest face and leaves room for the next part") {
        const loaded_mesh room(box_mesh(math::vec3(2.0f)));
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto walls = f.create_at(math::vec3(0.0f));
        physics::mesh_collider mesh = {};
        mesh.mesh = room.ref();
        CONJURE_REQUIRE_OK(f.world.add<physics::mesh_collider>(walls, mesh));
        // The same part also has a solid core. Neither that face nor the exit may take another slot.
        CONJURE_REQUIRE_OK(f.world.add<physics::box_collider>(walls));
        const auto behind = f.spawn_box(math::vec3(0.0f, 0.0f, 4.0f), physics::motion_type::STATIC);
        f.physics.push_transforms(STEP);
        const math::ray ray = {math::vec3(0.25f, 0.0f, -4.0f), math::vec3(0.0f, 0.0f, 1.0f)};
        std::array<physics::raycast_hit, 3> hits = {};
        for (const usize capacity : {2u, 3u}) {
            CAPTURE(capacity);
            REQUIRE(f.physics.raycast_all(ray, 10.0f, std::span(hits).first(capacity)) == 2);
            CHECK(hits[0].part == walls);
            CHECK(hits[0].distance == doctest::Approx(2.0f));
            CHECK(hits[1].part == behind);
            CHECK(hits[1].distance == doctest::Approx(7.5f));
        }
    }

    TEST_CASE("collision_mesh_asset - closest rays still hit the inner wall when filtering joined parts") {
        const loaded_mesh room(box_mesh(math::vec3(2.0f)));
        core::jobs::job_system jobs = {};
        physics_fixture f(jobs);
        const auto walls = f.create_at(math::vec3(0.0f));
        physics::mesh_collider mesh = {};
        mesh.mesh = room.ref();
        CONJURE_REQUIRE_OK(f.world.add<physics::mesh_collider>(walls, mesh));
        const auto tank = f.spawn_box(math::vec3(10.0f, 0.0f, 0.0f), physics::motion_type::STATIC);
        const auto turret = f.create_at(math::vec3(3.0f, 0.0f, 0.0f));
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(turret, scene::parent{tank}));
        CONJURE_REQUIRE_OK(f.world.add<physics::box_collider>(turret));
        f.physics.push_transforms(STEP);
        REQUIRE_FALSE(f.physics.has_body(turret));
        const math::ray ray = {math::vec3(0.25f, 0.0f, 0.0f), math::vec3(0.0f, 0.0f, 1.0f)};
        const auto check = [&](ecs::entity ignore) {
            physics::query_filter filter = {};
            filter.ignore = ignore;
            const auto hit = f.physics.raycast(ray, 4.0f, filter);
            REQUIRE(hit.has_value());
            CHECK(hit->entity == walls);
            CHECK(hit->distance == doctest::Approx(2.0f));
        };
        check(ecs::NULL_ENTITY);
        check(tank);
        check(turret);
        CONJURE_REQUIRE_OK(f.world.destroy_entity(turret));
        check(ecs::NULL_ENTITY);
    }

    TEST_CASE("collision_mesh_asset - a cart keeps its box after the last wheel leaves with a failed hull") {
        core::jobs::job_system jobs = {};
        const loaded_mesh repaired(box_mesh(math::vec3(0.5f)));
        assets::asset_slot slot = {};
        slot.id = repaired.id;
        slot.state.store(assets::asset_state::FAILED);
        auto settings = test_settings();
        settings.gravity = math::vec3(0.0f);
        physics_fixture f(jobs, settings);
        const auto cart = f.spawn_box(math::vec3(0.0f));
        physics::convex_collider hull = {};
        hull.offset.x = 5.0f;
        hull.mesh = assets::asset_ref<physics::collision_mesh_asset>(slot.id, &slot);
        CONJURE_REQUIRE_OK(f.world.add<physics::convex_collider>(cart, hull));
        const auto wheel = f.create_at(math::vec3(3.0f, 0.0f, 0.0f));
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(wheel, scene::parent{cart}));
        CONJURE_REQUIRE_OK(f.world.add<physics::box_collider>(wheel));
        const auto hit = [&](f32 x) {
            const math::ray ray = {math::vec3(x, 5.0f, 0.0f), math::vec3(0.0f, -1.0f, 0.0f)};
            const auto result = f.physics.raycast(ray, 10.0f);
            return result ? result->entity : ecs::NULL_ENTITY;
        };
        testing::log_capture logs = {};
        f.run_step();
        REQUIRE(hit(0.0f) == cart);
        REQUIRE(hit(3.0f) == cart);
        SUBCASE("remove before push") {
            CONJURE_REQUIRE_OK(f.world.destroy_entity(wheel));
        }
        SUBCASE("remove between push and step") {
            f.physics.push_transforms(STEP);
            CONJURE_REQUIRE_OK(f.world.destroy_entity(wheel));
            f.physics.step(STEP);
            f.physics.pull_transforms();
            f.physics.collect_contact_events();
            CHECK(hit(0.0f) == cart);
            CHECK(hit(3.0f).is_null());
        }
        f.run_steps(3);
        REQUIRE(f.physics.has_body(cart));
        CHECK(hit(0.0f) == cart);
        CHECK(hit(3.0f).is_null());
        CHECK(hit(5.0f).is_null());
        CHECK(logs.count(core::log_level::WARN) == 1);
        f.world.get<physics::convex_collider>(cart)->mesh = repaired.ref();
        f.physics.on_asset_reloaded(slot.id);
        f.run_step();
        CHECK(hit(5.0f) == cart);
    }

    TEST_CASE("collision_mesh_asset - a failed child leaves the body usable and can recover") {
        core::jobs::job_system jobs = {};
        const loaded_mesh repaired(box_mesh(math::vec3(0.5f)));
        assets::asset_slot slot = {};
        slot.id = repaired.id;
        slot.state.store(assets::asset_state::FAILED);
        SUBCASE("failed load") {
            CHECK(slot.state.load() == assets::asset_state::FAILED);
        }
        SUBCASE("loaded without a usable publication") {
            slot.state.store(assets::asset_state::LOADED);
        }
        auto settings = test_settings();
        settings.gravity = math::vec3(0.0f);
        physics_fixture f(jobs, settings);
        const auto cart = f.spawn_box(math::vec3(0.0f));
        const auto wheel = f.create_at(math::vec3(3.0f, 0.0f, 0.0f));
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(wheel, scene::parent{cart}));
        physics::convex_collider collider = {};
        collider.mesh = assets::asset_ref<physics::collision_mesh_asset>(slot.id, &slot);
        CONJURE_REQUIRE_OK(f.world.add<physics::convex_collider>(wheel, collider));
        const math::ray ray = {math::vec3(3.0f, 5.0f, 0.0f), math::vec3(0.0f, -1.0f, 0.0f)};
        testing::log_capture logs = {};
        f.run_steps(10);
        REQUIRE(f.physics.has_body(cart));
        CHECK_FALSE(f.physics.raycast(ray, 10.0f));
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(std::format("body {}: child {}", cart, wheel)));
        f.world.get<physics::convex_collider>(wheel)->mesh = repaired.ref();
        f.physics.on_asset_reloaded(slot.id);
        f.run_step();
        const auto hit = f.physics.raycast(ray, 10.0f);
        REQUIRE(hit.has_value());
        CHECK(hit->entity == cart);
        CHECK(logs.count(core::log_level::WARN) == 1);
    }

    TEST_CASE("collision_mesh_asset - a pending replacement for the only child hull preserves motion") {
        core::jobs::job_system jobs = {};
        const loaded_mesh initial(box_mesh(math::vec3(0.5f)));
        const loaded_mesh replacement(box_mesh(math::vec3(0.4f)), core::uuid(13, 27));
        physics_fixture f(jobs);
        const auto owner = f.create_at(math::vec3(0.0f, 5.0f, 0.0f));
        const auto part = f.create_at(math::vec3(0.0f));
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(part, scene::parent{owner}));
        physics::convex_collider hull = {};
        hull.mesh = initial.ref();
        CONJURE_REQUIRE_OK(f.world.add<physics::convex_collider>(part, hull));

        physics::rigid_body body = {};
        SUBCASE("the lift has finished moving") {
            body.motionType = physics::motion_type::KINEMATIC;
        }
        SUBCASE("the crate was woken and is falling") {
            body.flags |= physics::rigid_body_flags::START_ASLEEP;
        }
        CONJURE_REQUIRE_OK(f.world.add<physics::rigid_body>(owner, body));
        f.run_step();
        if (body.motionType == physics::motion_type::KINEMATIC) {
            math::transform move = {};
            move.position.y = 5.1f;
            move.rotation = glm::angleAxis(0.1f, math::vec3(0.0f, 1.0f, 0.0f));
            CONJURE_REQUIRE_OK(f.physics.move_kinematic(owner, move));
            f.run_step();
            REQUIRE(f.position_of(owner).y == doctest::Approx(5.1f));
        } else {
            REQUIRE(f.settled(owner));
            CONJURE_REQUIRE_OK(f.physics.wake(owner));
            f.run_steps(4);
            REQUIRE(f.position_of(owner).y < 5.0f);
        }
        const f32 height = f.position_of(owner).y;
        const f32 speed = f.world.get<physics::rigid_body>(owner)->linearVelocity.y;
        f.world.get<physics::convex_collider>(part)->mesh = assets::asset_ref<physics::collision_mesh_asset>(
          replacement.id
        );
        f.run_steps(3);
        REQUIRE_FALSE(f.physics.has_body(owner));
        f.world.get<physics::convex_collider>(part)->mesh = replacement.ref();
        f.run_step();
        REQUIRE(f.physics.has_body(owner));
        const auto &resumed = CONJURE_REQUIRE_NOT_NULL(f.world.get<physics::rigid_body>(owner));
        if (body.motionType == physics::motion_type::KINEMATIC) {
            CHECK(resumed.linearVelocity == math::vec3(0.0f));
            CHECK(resumed.angularVelocity == math::vec3(0.0f));
            CHECK(f.position_of(owner).y == doctest::Approx(height));
        } else {
            CHECK_FALSE(f.physics.is_sleeping(owner));
            CHECK(resumed.linearVelocity.y < speed);
            CHECK(f.position_of(owner).y < height);
        }
    }

    TEST_CASE("collision_mesh_asset - a quiet grouped mesh follows owner motion type and asset changes") {
        core::jobs::job_system jobs = {};
        loaded_mesh initial(box_mesh(math::vec3(0.5f)));
        const loaded_mesh wide(box_mesh(math::vec3(1.5f)), core::uuid(13, 27));
        auto settings = test_settings();
        settings.gravity = math::vec3(0.0f);
        physics_fixture f(jobs, settings);
        const auto owner = f.spawn_box(math::vec3(0.0f), physics::motion_type::STATIC);
        const auto group = f.create_at(math::vec3(1.0f, 0.0f, 0.0f));
        const auto part = f.create_at(math::vec3(2.0f, 0.0f, 0.0f));
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(group, scene::parent{owner}));
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(part, scene::parent{group}));
        physics::mesh_collider mesh = {};
        mesh.mesh = initial.ref();
        CONJURE_REQUIRE_OK(f.world.add<physics::mesh_collider>(part, mesh));
        const auto hit = [&](f32 x) {
            const math::ray ray = {math::vec3(x, 5.0f, 0.0f), math::vec3(0.0f, -1.0f, 0.0f)};
            const auto result = f.physics.raycast(ray, 10.0f);
            return result ? result->entity : ecs::NULL_ENTITY;
        };
        f.run_steps(4);
        REQUIRE(hit(3.0f) == owner);
        REQUIRE(hit(4.0f).is_null());
        SUBCASE("dynamic owners omit concave parts") {
            testing::log_capture logs = {};
            f.world.get<physics::rigid_body>(owner)->motionType = physics::motion_type::DYNAMIC;
            f.run_step();
            CHECK(hit(3.0f).is_null());
            CHECK(logs.contains("UNSUPPORTED_SHAPE_FOR_MOTION"));
            CHECK(logs.contains("Simplified"));
            CHECK(logs.contains("Add a Convex Collider"));
            CHECK(logs.contains("place the model again"));
        }
        SUBCASE("withdraw and republish the slot without editing the collider") {
            initial.handle.reset();
            REQUIRE(initial.manager->collect() == 1);
            REQUIRE(mesh.mesh.get() == nullptr);
            f.physics.on_asset_reloaded(initial.id, mesh.mesh.version());
            f.run_steps(4);
            CHECK(hit(3.0f).is_null());
            REQUIRE(hit(0.0f) == owner);
            assets::cooked_blob_header header = {};
            header.type = assets::asset_type_traits<physics::collision_mesh_asset>::id();
            header.typeVersion = 1;
            header.importerVersion = 1;
            header.id = initial.id;
            initial.source->add(assets::make_cooked_blob(header, {}, wide.ref().get()->to_payload()));
            const auto loaded = initial.manager->load_blocking(initial.id);
            CONJURE_REQUIRE_OK(loaded);
            REQUIRE(mesh.mesh.get() != nullptr);
            f.physics.on_asset_reloaded(initial.id, mesh.mesh.version());
            f.run_step();
            CHECK(hit(4.0f) == owner);
        }
        SUBCASE("replace the loaded asset") {
            f.world.get<physics::mesh_collider>(part)->mesh = wide.ref();
            f.run_step();
            CHECK(hit(4.0f) == owner);
        }
        CHECK(hit(0.0f) == owner);
    }

    TEST_CASE("collision_mesh_asset - a queued hull can fail after a quiet push without an ECS write") {
        core::jobs::job_system jobs = {};
        assets::asset_slot slot = {};
        slot.id = core::uuid(13, 27);
        slot.state.store(assets::asset_state::QUEUED);
        auto settings = test_settings();
        settings.gravity = math::vec3(0.0f);
        physics_fixture f(jobs, settings);
        const auto owner = f.spawn_box(math::vec3(0.0f));
        const auto group = f.create_at(math::vec3(1.0f, 0.0f, 0.0f));
        const auto part = f.create_at(math::vec3(2.0f, 0.0f, 0.0f));
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(group, scene::parent{owner}));
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(part, scene::parent{group}));
        CONJURE_REQUIRE_OK(f.world.add<physics::box_collider>(part));
        f.run_steps(4);
        REQUIRE(f.physics.has_body(owner));
        auto target = owner;
        SUBCASE("owner hull") {}
        SUBCASE("part hull") {
            target = part;
        }
        physics::convex_collider hull = {};
        hull.mesh = assets::asset_ref<physics::collision_mesh_asset>(slot.id, &slot);
        CONJURE_REQUIRE_OK(f.world.add<physics::convex_collider>(target, hull));
        testing::log_capture logs = {};
        f.run_steps(4);
        REQUIRE(logs.count(core::log_level::WARN) == 0);
        slot.state.store(assets::asset_state::FAILED);
        f.run_steps(4);
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains("skipped unavailable collision asset"));
        CHECK(f.physics.has_body(owner));
        CHECK_FALSE(f.physics.has_body(part));
    }

    TEST_CASE("collision_mesh_asset - a waiting child defers every leaf and its warnings") {
        core::jobs::job_system jobs = {};
        const loaded_mesh loaded(box_mesh(math::vec3(0.5f)));
        physics_fixture f(jobs, test_settings());
        const auto cart = f.spawn_box(math::vec3(0.0f));
        const auto ball = f.create_at(math::vec3(2.0f, 0.0f, 0.0f));
        const auto wheel = f.create_at(math::vec3(4.0f, 0.0f, 0.0f));
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(ball, scene::parent{cart}));
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(wheel, scene::parent{cart}));
        f.world.get<scene::local_transform>(ball)->scale.x = 3.0f;
        CONJURE_REQUIRE_OK(f.world.add<physics::sphere_collider>(ball));
        physics::convex_collider collider = {};
        collider.mesh = assets::asset_ref<physics::collision_mesh_asset>(loaded.id);
        CONJURE_REQUIRE_OK(f.world.add<physics::convex_collider>(wheel, collider));
        testing::log_capture logs = {};
        f.run_steps(10);
        CHECK_FALSE(f.physics.has_body(cart));
        CHECK(logs.count(core::log_level::WARN) == 0);
        f.world.get<physics::convex_collider>(wheel)->mesh = loaded.ref();
        f.run_step();
        CHECK(f.physics.has_body(cart));
        CHECK(warnings_with(logs, "INVALID_SHAPE_SCALE") == 1);
    }

    TEST_CASE("collision_mesh_asset - child hulls wait together and a transfer leaves valid siblings") {
        core::jobs::job_system jobs = {};
        const loaded_mesh hull(box_mesh(math::vec3(0.5f)));
        const loaded_mesh second(box_mesh(math::vec3(0.4f)), core::uuid(13, 27));
        auto settings = test_settings();
        settings.gravity = math::vec3(0.0f);
        physics_fixture f(jobs, settings);
        const auto owner = f.spawn_box(math::vec3(0.0f));
        const auto first = f.create_at(math::vec3(3.0f, 0.0f, 0.0f));
        const auto other = f.create_at(math::vec3(6.0f, 0.0f, 0.0f));
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(first, scene::parent{owner}));
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(other, scene::parent{owner}));
        const auto kept = f.create_at(math::vec3(9.0f, 0.0f, 0.0f));
        CONJURE_REQUIRE_OK(f.world.add<scene::parent>(kept, scene::parent{owner}));
        CONJURE_REQUIRE_OK(f.world.add<physics::box_collider>(kept));
        physics::convex_collider convex = {};
        convex.mesh = hull.ref();
        CONJURE_REQUIRE_OK(f.world.add<physics::convex_collider>(first, convex));
        convex.mesh = assets::asset_ref<physics::collision_mesh_asset>(second.id);
        CONJURE_REQUIRE_OK(f.world.add<physics::convex_collider>(other, convex));
        f.run_step();
        CHECK_FALSE(f.physics.has_body(owner));
        f.world.get<physics::convex_collider>(other)->mesh = second.ref();
        f.run_step();
        const auto at = [&](f32 x) {
            const math::ray ray = {math::vec3(x, 4.0f, 0.0f), math::vec3(0.0f, -1.0f, 0.0f)};
            const auto hit = f.physics.raycast(ray, 6.0f);
            return hit ? hit->entity : ecs::NULL_ENTITY;
        };
        REQUIRE(at(3.0f) == owner);
        REQUIRE(at(6.0f) == owner);
        REQUIRE(at(9.0f) == owner);
        f.physics.on_asset_reloaded(hull.id);
        f.physics.on_asset_reloaded(second.id);
        f.run_step();
        CHECK(f.physics.body_count() == 1);
        CONJURE_REQUIRE_OK(f.world.remove<scene::parent>(first));
        f.world.get<physics::convex_collider>(other)->mesh =
          assets::asset_ref<physics::collision_mesh_asset>(core::uuid(2, 6));
        f.run_step();
        CHECK(at(0.0f) == owner);
        CHECK(at(3.0f) == first);
        CHECK(at(6.0f).is_null());
        CHECK(at(9.0f) == owner);
        CONJURE_CHECK_OK(f.physics.validate());
    }

    TEST_CASE("collision_mesh_asset - from_geometry rejects bad indices and keeps only proper triangles") {
        const std::array<math::vec3, 4> positions = {
            math::vec3(0.0f), math::vec3(1.0f, 0.0f, 0.0f), math::vec3(0.0f, 0.0f, 1.0f), math::vec3(2.0f, 0.0f, 0.0f)
        };
        const std::array<u32, 3> outOfRange = {0, 1, 9};
        CONJURE_CHECK_ERROR(
          physics::collision_mesh_asset::from_geometry(positions, outOfRange),
          physics::physics_error::GEOMETRY_INVALID
        );
        const std::array<u32, 4> notTriangles = {0, 1, 2, 3};
        CONJURE_CHECK_ERROR(
          physics::collision_mesh_asset::from_geometry(positions, notTriangles),
          physics::physics_error::GEOMETRY_INVALID
        );
        const std::array<u32, 6> degenerate = {0, 0, 1, 0, 1, 3};   // repeated vertex, then collinear
        CONJURE_CHECK_ERROR(
          physics::collision_mesh_asset::from_geometry(positions, degenerate),
          physics::physics_error::GEOMETRY_INVALID
        );
        CONJURE_CHECK_ERROR(
          physics::collision_mesh_asset::from_geometry(positions, std::span<const u32>()),
          physics::physics_error::GEOMETRY_INVALID
        );
        const std::array<math::vec3, 3> notFinite = {
            math::vec3(0.0f), math::vec3(std::numeric_limits<f32>::quiet_NaN()), math::vec3(1.0f)
        };
        const std::array<u32, 3> one = {0, 1, 2};
        CONJURE_CHECK_ERROR(
          physics::collision_mesh_asset::from_geometry(notFinite, one),
          physics::physics_error::GEOMETRY_INVALID
        );

        const std::array<u32, 9> mixed = {0, 1, 2, 0, 0, 1, 1, 3, 2};
        const core::result<physics::collision_mesh_asset> mesh = physics::collision_mesh_asset::from_geometry(
          positions,
          mixed
        );
        CONJURE_REQUIRE_OK(mesh);
        CHECK(mesh.value().triangle_count() == 2);
        CHECK(mesh.value().vertex_count() == 4);
        CHECK(mesh.value().indices().size() == 6);
        CHECK(mesh.value().bounds().min == math::vec3(0.0f));
        CHECK(mesh.value().bounds().max == math::vec3(2.0f, 0.0f, 1.0f));
        CHECK_FALSE(mesh.value().has_shapes());
        CHECK(mesh.value().shapes() == nullptr);
        const physics::collision_mesh_asset empty = {};
        CHECK(empty.triangle_count() == 0);
        CHECK_FALSE(empty.bounds().is_valid());
    }

    TEST_CASE("collision_mesh_asset - the payload round trips with 16-byte aligned sections") {
        const physics::collision_mesh_asset mesh = box_mesh(math::vec3(1.0f, 2.0f, 3.0f));
        const std::vector<std::byte> payload = mesh.to_payload();
        CHECK(payload.size() % physics::COLLISION_MESH_SECTION_ALIGNMENT == 0);
        // 16-byte header, 8 vertices * 12 bytes = 96 (ends at 112), indices at 112.
        CHECK(payload.size() == 112 + 36 * 4);
        const core::result<physics::collision_mesh_asset> parsed = physics::collision_mesh_asset::from_payload(payload);
        CONJURE_REQUIRE_OK(parsed);
        CHECK(parsed.value().vertex_count() == 8);
        CHECK(parsed.value().triangle_count() == 12);
        CHECK(parsed.value().to_payload() == payload);
        CHECK(parsed.value().bounds() == mesh.bounds());

        std::vector<std::byte> truncated(payload.begin(), payload.begin() + 60);
        CONJURE_CHECK_ERROR(
          physics::collision_mesh_asset::from_payload(truncated),
          physics::physics_error::GEOMETRY_INVALID
        );
        CONJURE_CHECK_ERROR(
          physics::collision_mesh_asset::from_payload(std::span<const std::byte>()),
          physics::physics_error::GEOMETRY_INVALID
        );
    }

    TEST_CASE("collision_mesh_importer - ramp.glb imports with the node transform baked and is byte-identical twice") {
        const ramp_source ramp = make_ramp_glb();
        core::vfs::memory_file_system fileSystem = {};
        const core::result<assets::import_output> first = import_bytes(
          "assets://physics/ramp.glb",
          ramp.glb,
          fileSystem
        );
        CONJURE_REQUIRE_OK(first);
        REQUIRE(first.value().assets.size() == 1);
        const assets::imported_asset &primary = first.value().assets[0];
        CHECK(primary.subPath.empty());
        CHECK(primary.displayName == "ramp");
        CHECK(primary.type == assets::asset_type_traits<physics::collision_mesh_asset>::id());
        const core::result<physics::collision_mesh_asset> mesh =
          physics::collision_mesh_asset::from_payload(primary.payload);
        CONJURE_REQUIRE_OK(mesh);
        CHECK(mesh.value().vertex_count() == ramp.vertexCount);
        CHECK(mesh.value().indices().size() == ramp.indexCount);
        // The node rotates the flat quad by 30 degrees about z and lifts it one metre: the corner at
        // x = 2 ends up at y = 1 + 2 sin(30) = 2.
        f32 highest = -1.0e9f;
        for (const math::vec3 &position : mesh.value().positions()) {
            highest = std::max(highest, position.y);
        }
        CHECK(highest == doctest::Approx(2.0f).epsilon(0.001));
        CHECK(mesh.value().bounds().min.y == doctest::Approx(0.0f).epsilon(0.01));

        const core::result<assets::import_output> second = import_bytes(
          "assets://physics/ramp.glb",
          ramp.glb,
          fileSystem
        );
        CONJURE_REQUIRE_OK(second);
        CHECK(second.value().assets[0].payload == primary.payload);
    }

    TEST_CASE("collision_mesh_importer - hull.obj parses quads and relative indices") {
        core::vfs::memory_file_system fileSystem = {};
        const std::vector<std::byte> obj = bytes_of(HULL_OBJ);
        const core::result<assets::import_output> imported = import_bytes("assets://physics/hull.obj", obj, fileSystem);
        CONJURE_REQUIRE_OK(imported);
        const core::result<physics::collision_mesh_asset> mesh =
          physics::collision_mesh_asset::from_payload(imported.value().assets[0].payload);
        CONJURE_REQUIRE_OK(mesh);
        CHECK(mesh.value().vertex_count() == 8);
        CHECK(mesh.value().triangle_count() == 12);
        CHECK(mesh.value().bounds().min == math::vec3(-0.5f));
        CHECK(mesh.value().bounds().max == math::vec3(0.5f));

        const std::vector<std::byte> broken = bytes_of("v 0 0 0\nv 1 0 0\nf 1 2 9\n");
        const core::result<assets::import_output> failed = import_bytes(
          "assets://physics/broken.obj",
          broken,
          fileSystem
        );
        CONJURE_CHECK_ERROR(failed, assets::assets_error::IMPORT_FAILED);
        if (!failed.has_value()) {
            CHECK(failed.get_error().message().find("line 3") != std::string::npos);
        }
        const std::vector<std::byte> noTriangles = bytes_of("v 0 0 0\nv 1 0 0\nv 2 0 0\nf 1 2 3\n");
        CONJURE_CHECK_ERROR(
          import_bytes("assets://physics/flat.obj", noTriangles, fileSystem),
          assets::assets_error::IMPORT_FAILED
        );
        const std::vector<std::byte> garbage = bytes_of("not a gltf file at all, long enough to pass the size check");
        CONJURE_CHECK_ERROR(
          import_bytes("assets://physics/garbage.gltf", garbage, fileSystem),
          assets::assets_error::IMPORT_FAILED
        );
    }

    TEST_CASE("regression - review 17 an OBJ face with more than 63 vertices is a parse error not a truncation") {
        core::vfs::memory_file_system fileSystem = {};
        // A 70-gon fan: 70 vertices on a circle plus one face naming them all.
        std::string obj = {};
        for (u32 index = 0; index < 70; ++index) {
            const f32 angle = static_cast<f32>(index) * 6.2831853f / 70.0f;
            obj += "v " + std::to_string(std::cos(angle)) + " 0 " + std::to_string(std::sin(angle)) + "\n";
        }
        obj += "f";
        for (u32 index = 1; index <= 70; ++index) {
            obj += " " + std::to_string(index);
        }
        obj += "\n";
        const core::result<assets::import_output> failed = import_bytes(
          "assets://physics/wide.obj",
          bytes_of(obj),
          fileSystem
        );
        CONJURE_CHECK_ERROR(failed, assets::assets_error::IMPORT_FAILED);
        if (!failed.has_value()) {
            CHECK(failed.get_error().message().find("line 71") != std::string::npos);
            CHECK(failed.get_error().message().find("too many") != std::string::npos);
        }
        // Exactly 63 corners (64 tokens) still fit.
        std::string wide = obj.substr(0, obj.find("f"));
        wide += "f";
        for (u32 index = 1; index <= 63; ++index) {
            wide += " " + std::to_string(index);
        }
        wide += "\n";
        const core::result<assets::import_output> imported = import_bytes(
          "assets://physics/fits.obj",
          bytes_of(wide),
          fileSystem
        );
        CONJURE_REQUIRE_OK(imported);
        const core::result<physics::collision_mesh_asset> mesh =
          physics::collision_mesh_asset::from_payload(imported.value().assets[0].payload);
        CONJURE_REQUIRE_OK(mesh);
        CHECK(mesh.value().triangle_count() == 61);
    }

    TEST_CASE("collision_mesh_importer - welding merges vertices within weld_distance") {
        core::vfs::memory_file_system fileSystem = {};
        const std::vector<std::byte> obj = bytes_of("v 0 0 0\nv 1 0 0\nv 0 0 1\nv 1.00001 0 0\nf 1 2 3\nf 3 4 1\n");
        const core::result<assets::import_output> welded = import_bytes("assets://physics/weld.obj", obj, fileSystem);
        CONJURE_REQUIRE_OK(welded);
        const core::result<physics::collision_mesh_asset> mesh =
          physics::collision_mesh_asset::from_payload(welded.value().assets[0].payload);
        CONJURE_REQUIRE_OK(mesh);
        CHECK(mesh.value().vertex_count() == 3);
        CHECK(mesh.value().triangle_count() == 2);

        const core::json::document settings = core::json::object({{"weld_distance", 0.0}});
        const core::result<assets::import_output> unwelded = import_bytes(
          "assets://physics/weld.obj",
          obj,
          fileSystem,
          settings.root()
        );
        CONJURE_REQUIRE_OK(unwelded);
        const core::result<physics::collision_mesh_asset> raw =
          physics::collision_mesh_asset::from_payload(unwelded.value().assets[0].payload);
        CONJURE_REQUIRE_OK(raw);
        CHECK(raw.value().vertex_count() == 4);
    }

    TEST_CASE("collision_mesh_importer - welding merges every duplicate of a vertex that shares a cell with another") {
        // With a 1 m weld distance the first two vertices share a grid cell but are too far apart to weld; the
        // third duplicates the second and must still find it although the cell already has a vertex.
        core::vfs::memory_file_system fileSystem = {};
        const std::vector<std::byte> obj = bytes_of(
          "v 0.05 0.05 0.05\nv 0.95 0.95 0.95\nv 0.95 0.95 0.95\nv 5 0 0\nv 0 5 0\nv 0 0 5\n"
          "f 1 4 5\nf 2 5 6\nf 3 6 4\n"
        );
        const core::json::document settings = core::json::object({{"weld_distance", 1.0}});
        const core::result<assets::import_output> imported = import_bytes(
          "assets://physics/cell.obj",
          obj,
          fileSystem,
          settings.root()
        );
        CONJURE_REQUIRE_OK(imported);
        const core::result<physics::collision_mesh_asset> mesh =
          physics::collision_mesh_asset::from_payload(imported.value().assets[0].payload);
        CONJURE_REQUIRE_OK(mesh);
        CHECK(mesh.value().vertex_count() == 5);
        CHECK(mesh.value().triangle_count() == 3);
    }

    TEST_CASE("collision_mesh_importer - a glTF accessor larger than its buffer view is a parse failure not a crash") {
        core::vfs::memory_file_system fileSystem = {};
        ramp_layout layout = {};
        layout.positionCount = 3000000;
        const ramp_source oversized = make_ramp_glb(layout);
        CONJURE_CHECK_ERROR(
          import_bytes("assets://physics/oversized.glb", oversized.glb, fileSystem),
          assets::assets_error::IMPORT_FAILED
        );
    }

    TEST_CASE(
      "collision_mesh_importer - a glTF whose external buffer file is shorter than its declared byteLength is a "
      "parse failure not a crash"
    ) {
        // The accessor fits the declared buffer, so only the length of the file actually read can catch it.
        core::vfs::memory_file_system fileSystem = {};
        CONJURE_REQUIRE_OK(fileSystem.write_file("assets/physics/short.bin", std::vector<std::byte>(48)));
        const std::string json = std::string(R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],)")
          + R"("nodes":[{"mesh":0}],"meshes":[{"primitives":[{"attributes":{"POSITION":0}}]}],)"
          + R"("accessors":[{"bufferView":0,"componentType":5126,"count":3000000,"type":"VEC3",)"
          + R"("min":[0,0,0],"max":[1,1,1]}],)"
          + R"("bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":36000000}],)"
          + R"("buffers":[{"uri":"short.bin","byteLength":36000000}]})";
        const core::result<assets::import_output> imported = import_bytes(
          "assets://physics/short.gltf",
          bytes_of(json),
          fileSystem
        );
        CONJURE_CHECK_ERROR(imported, assets::assets_error::IMPORT_FAILED);
        if (!imported.has_value()) {
            CHECK(imported.get_error().message().find("short.bin") != std::string::npos);
        }
    }

    TEST_CASE(
      "collision_mesh_importer - a glTF primitive whose index count is not a multiple of three is a parse failure"
    ) {
        // Four indices plus five: the total is a multiple of three, so only a per-primitive check catches it.
        core::vfs::memory_file_system fileSystem = {};
        ramp_layout layout = {};
        layout.primitives = {index_range{0, 4}, index_range{1, 5}};
        const ramp_source ragged = make_ramp_glb(layout);
        const core::result<assets::import_output> imported = import_bytes(
          "assets://physics/ragged.glb",
          ragged.glb,
          fileSystem
        );
        CONJURE_CHECK_ERROR(imported, assets::assets_error::IMPORT_FAILED);
        if (!imported.has_value()) {
            CHECK(imported.get_error().message().find("multiple of three") != std::string::npos);
        }
    }

    TEST_CASE("collision_mesh_importer - a mirrored glTF node keeps its triangles facing the same way") {
        core::vfs::memory_file_system fileSystem = {};
        ramp_layout layout = {};
        layout.nodeTransform = R"("scale":[-1,1,1])";
        const ramp_source mirrored = make_ramp_glb(layout);
        const core::result<assets::import_output> imported = import_bytes(
          "assets://physics/mirrored.glb",
          mirrored.glb,
          fileSystem
        );
        CONJURE_REQUIRE_OK(imported);
        const core::result<physics::collision_mesh_asset> mesh =
          physics::collision_mesh_asset::from_payload(imported.value().assets[0].payload);
        CONJURE_REQUIRE_OK(mesh);
        REQUIRE(mesh.value().triangle_count() == 2);
        const std::span<const math::vec3> positions = mesh.value().positions();
        const std::span<const u32> indices = mesh.value().indices();
        for (u32 triangle = 0; triangle < mesh.value().triangle_count(); ++triangle) {
            CAPTURE(triangle);
            const math::vec3 &a = positions[indices[triangle * 3]];
            const math::vec3 &b = positions[indices[triangle * 3 + 1]];
            const math::vec3 &c = positions[indices[triangle * 3 + 2]];
            // The authored winding is counter-clockwise seen from above (+y), the face Jolt collides with.
            CHECK(glm::cross(b - a, c - a).y > 0.0f);
        }
    }

    TEST_CASE("outline_convex_hull - a box off the origin: its eight corners where they lie and its twelve edges") {
        // Jolt keeps a hull about its centre of mass: the outline is in the mesh's own space all the same.
        const math::vec3 shift(3.0f, 1.0f, -2.0f);
        const physics::collision_mesh_asset centred = box_mesh(math::vec3(1.0f, 0.5f, 0.25f));
        std::vector<math::vec3> positions(centred.positions().begin(), centred.positions().end());
        for (math::vec3 &position : positions) {
            position += shift;
        }
        const core::result<physics::collision_mesh_asset> box =
          physics::collision_mesh_asset::from_geometry(positions, centred.indices());
        CONJURE_REQUIRE_OK(box);
        const core::result<physics::convex_hull_outline> outline = physics::outline_convex_hull(box.value(), 0.05f);
        CONJURE_REQUIRE_OK(outline);
        const std::vector<math::vec3> &corners = outline.value().corners;
        REQUIRE(corners.size() == 8);
        for (const math::vec3 &corner : corners) {
            CAPTURE(corner.x);
            CAPTURE(corner.y);
            CAPTURE(corner.z);
            const math::vec3 local = corner - shift;
            CHECK(std::abs(local.x) == doctest::Approx(1.0f));
            CHECK(std::abs(local.y) == doctest::Approx(0.5f));
            CHECK(std::abs(local.z) == doctest::Approx(0.25f));
        }
        // The two triangles of each side make one face: twelve edges, each along one axis, its lower index first.
        const std::vector<std::array<u32, 2>> &edges = outline.value().edges;
        REQUIRE(edges.size() == 12);
        std::array<usize, 3> along = {0, 0, 0};
        for (const std::array<u32, 2> &edge : edges) {
            REQUIRE(edge[1] < corners.size());
            CHECK(edge[0] < edge[1]);
            const math::vec3 span = glm::abs(corners[edge[1]] - corners[edge[0]]);
            const usize axis = span.x > 0.01f ? 0 : (span.y > 0.01f ? 1 : 2);
            ++along[axis];
            const std::array<f32, 3> lengths = {2.0f, 1.0f, 0.5f};
            CHECK(span[static_cast<math::vec3::length_type>(axis)] == doctest::Approx(lengths[axis]));
        }
        CHECK(along == std::array<usize, 3>{4, 4, 4});
        CHECK(std::is_sorted(edges.begin(), edges.end()));
    }

    TEST_CASE("outline_convex_hull - the hull of the points: a dent and a point inside are left out") {
        // A unit cube whose +z side is pushed in to its centre: the mesh is not convex, its hull is the cube.
        const physics::collision_mesh_asset cube = box_mesh(math::vec3(0.5f));
        std::vector<math::vec3> positions(cube.positions().begin(), cube.positions().end());
        positions.push_back(math::vec3(0.0f));
        // box_mesh's other five sides, then its +z side as four triangles to the dent, index 8.
        const std::array<u32, 42> indices = {
            0, 2, 1, 1, 2, 3,  0, 1, 5, 0, 5, 4,  2, 6, 7, 2, 7, 3,  0, 4, 6, 0, 6, 2,
            1, 3, 7, 1, 7, 5,  4, 5, 8, 5, 7, 8,  7, 6, 8, 6, 4, 8,
        };
        const core::result<physics::collision_mesh_asset> dented =
          physics::collision_mesh_asset::from_geometry(positions, indices);
        CONJURE_REQUIRE_OK(dented);
        const core::result<physics::convex_hull_outline> outline = physics::outline_convex_hull(dented.value(), 0.0f);
        CONJURE_REQUIRE_OK(outline);
        CHECK(outline.value().corners.size() == 8);
        CHECK(outline.value().edges.size() == 12);
        for (const math::vec3 &corner : outline.value().corners) {
            CHECK(glm::length(corner) == doctest::Approx(std::sqrt(0.75f)));
        }
        // A negative radius counts as none, as the physics world takes it.
        const core::result<physics::convex_hull_outline> negative = physics::outline_convex_hull(dented.value(), -1.0f);
        CONJURE_REQUIRE_OK(negative);
        CHECK(negative.value().edges == outline.value().edges);
    }

    TEST_CASE("outline_convex_hull - points that make no hull are SHAPE_CREATE_FAILED") {
        const physics::collision_mesh_asset empty = {};
        CONJURE_CHECK_ERROR(physics::outline_convex_hull(empty, 0.05f), physics::physics_error::SHAPE_CREATE_FAILED);
        // A triangle far smaller than Jolt's hull tolerance (a proper triangle to the asset).
        const std::array<math::vec3, 3> tiny = {
            math::vec3(0.0f),
            math::vec3(1.0e-6f, 0.0f, 0.0f),
            math::vec3(0.0f, 1.0e-6f, 0.0f),
        };
        const std::array<u32, 3> one = {0, 1, 2};
        const core::result<physics::collision_mesh_asset> speck =
          physics::collision_mesh_asset::from_geometry(tiny, one);
        CONJURE_REQUIRE_OK(speck);
        CONJURE_CHECK_ERROR(
          physics::outline_convex_hull(speck.value(), 0.0f),
          physics::physics_error::SHAPE_CREATE_FAILED
        );
    }

    TEST_CASE("collision_mesh_asset - tiny faces survive loading without scaling a joint anchor") {
        const std::array<math::vec3, 3> points = {
            math::vec3(0.0f), math::vec3(0.0005f, 0.0f, 0.0f), math::vec3(0.0f, 0.0005f, 0.0f)
        };
        constexpr std::array<u32, 3> indices = {0, 1, 2};
        const auto geometry = physics::collision_mesh_asset::from_geometry(points, indices);
        CONJURE_REQUIRE_OK(geometry);
        CHECK(geometry->retained_triangle_count() == 1);
        const loaded_mesh loaded(geometry.value());
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        const auto ceiling = fixture.create_at(math::vec3(0.0f));
        physics::mesh_collider mesh = {};
        mesh.mesh = loaded.ref();
        CONJURE_REQUIRE_OK(fixture.world.add<physics::mesh_collider>(ceiling, mesh));
        const auto weight = fixture.spawn_box(math::vec3(2.0f, -1.0f, 0.0f));
        physics::joint cable = {};
        cable.kind = physics::joint_kind::DISTANCE;
        cable.toWorld = false;
        cable.other = ceiling;
        cable.otherAnchor = math::vec3(2.0f, 0.0f, 0.0f);
        cable.maximumLength = 1.0f;
        CONJURE_REQUIRE_OK(fixture.world.add<physics::joint>(weight, cable));
        fixture.run_steps(60);
        CHECK(glm::distance(fixture.transform_position(weight), math::vec3(2.0f, -1.0f, 0.0f)) < 0.01f);
    }

    TEST_CASE("collision_mesh_asset - the loader builds the Jolt shape on load") {
        const loaded_mesh loaded(box_mesh(math::vec3(0.5f)));
        const physics::collision_mesh_asset *mesh = loaded.ref().get();
        REQUIRE(mesh != nullptr);
        CHECK(mesh->has_shapes());
        CHECK(mesh->triangle_count() == 12);
    }

    TEST_CASE("switched off - a mesh_collider is solid while the rigid_body beside it is off") {
        // Jolt has no moving mesh, so on a DYNAMIC body the collider is left out and there is no body at all.
        const loaded_mesh loaded(box_mesh(math::vec3(0.5f)));
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        const ecs::entity prop = fixture.create_at(math::vec3(0.0f, 2.0f, 0.0f));
        CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(prop));
        physics::mesh_collider mesh = {};
        mesh.mesh = loaded.ref();
        CONJURE_REQUIRE_OK(fixture.world.add<physics::mesh_collider>(prop, mesh));
        const ecs::component_id rigidBody = fixture.registry.id_of<physics::rigid_body>();
        testing::log_capture logs = {};
        fixture.run_steps(2);
        REQUIRE_FALSE(fixture.physics.has_body(prop));
        REQUIRE(warnings_with(logs, "UNSUPPORTED_SHAPE_FOR_MOTION") == 1);

        CONJURE_REQUIRE_OK(fixture.world.set_component_enabled(prop, rigidBody, false));
        fixture.run_steps(5);
        CHECK(fixture.physics.has_body(prop));
        math::ray down = {};
        down.origin = math::vec3(0.1f, 10.0f, 0.2f);
        down.direction = math::vec3(0.0f, -1.0f, 0.0f);
        const std::optional<physics::raycast_hit> hit = fixture.physics.raycast(down, 100.0f);
        REQUIRE(hit.has_value());
        CHECK(hit->entity == prop);
        CHECK(hit->point.y == doctest::Approx(2.5f));
        CHECK(fixture.transform_position(prop) == math::vec3(0.0f, 2.0f, 0.0f));
        CHECK(warnings_with(logs, "UNSUPPORTED_SHAPE_FOR_MOTION") == 1);

        CONJURE_REQUIRE_OK(fixture.world.set_component_enabled(prop, rigidBody, true));
        fixture.run_steps(2);
        CHECK_FALSE(fixture.physics.has_body(prop));
        CHECK(warnings_with(logs, "UNSUPPORTED_SHAPE_FOR_MOTION") == 2);
    }

    TEST_CASE("collision_mesh_asset - a sphere dropped on a ramp mesh slides and lands at the analytic x") {
        for_each_job_mode([](core::jobs::job_system &jobs) {
            // A ramp rising 30 degrees towards -x, from x = 0 (y = 0) up to x = -8 (y = 8 tan 30).
            const f32 slope = std::tan(math::radians(30.0f));
            const std::array<math::vec3, 4> positions = {
                math::vec3(-8.0f, 8.0f * slope, -4.0f),
                math::vec3(0.0f, 0.0f, -4.0f),
                math::vec3(0.0f, 0.0f, 4.0f),
                math::vec3(-8.0f, 8.0f * slope, 4.0f),
            };
            // Counter-clockwise seen from above: Jolt simulates against the front face of a mesh triangle.
            const std::array<u32, 6> indices = {0, 2, 1, 0, 3, 2};
            const core::result<physics::collision_mesh_asset> geometry = physics::collision_mesh_asset::from_geometry(
              positions,
              indices
            );
            CONJURE_REQUIRE_OK(geometry);
            const loaded_mesh loaded(geometry.value());

            physics::physics_settings settings = test_settings();
            settings.allowSleeping = false;
            physics_fixture fixture(jobs, settings);
            const ecs::entity ramp = fixture.create_at(math::vec3(0.0f));
            physics::mesh_collider collider = {};
            collider.mesh = loaded.ref();
            CONJURE_REQUIRE_OK(fixture.world.add<physics::mesh_collider>(ramp, collider));
            (void)fixture.spawn_ground();
            const ecs::entity ball = fixture.create_at(math::vec3(-4.0f, 4.0f * slope + 2.0f, 0.0f));
            physics::rigid_body body = {};
            body.linearDamping = 0.0f;
            body.flags = physics::rigid_body_flags::NONE;
            CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(ball, body));
            CONJURE_REQUIRE_OK(fixture.world.add<physics::sphere_collider>(ball));
            physics::physics_material slippery = {};
            slippery.friction = 0.0f;
            CONJURE_REQUIRE_OK(fixture.world.add<physics::physics_material>(ball, slippery));
            fixture.run_steps(2);
            REQUIRE(fixture.physics.has_body(ramp));
            REQUIRE(fixture.physics.has_body(ball));

            // Frictionless slide: the ball reaches the foot of the ramp (x = 0) and rolls on along +x
            // on the ground; after 240 steps it is past the ramp and resting at radius height.
            fixture.run_steps(240);
            const math::vec3 position = fixture.position_of(ball);
            CHECK(position.x > 0.5f);
            CHECK(position.y == doctest::Approx(0.5f).epsilon(0.05));
            // The ramp's bottom edge is a hit for a ray from above (-4, 10, 0): the surface is there.
            math::ray ray = {};
            ray.origin = math::vec3(-4.0f, 10.0f, 0.0f);
            ray.direction = math::vec3(0.0f, -1.0f, 0.0f);
            const std::optional<physics::raycast_hit> hit = fixture.physics.raycast(ray, 20.0f);
            REQUIRE(hit.has_value());
            CHECK(hit->entity == ramp);
            CHECK(hit->point.y == doctest::Approx(4.0f * slope).epsilon(0.01));
        });
    }

    TEST_CASE("collision_mesh_asset - a convex collider stacks on a box") {
        core::jobs::job_system jobs = {};
        const loaded_mesh loaded(box_mesh(math::vec3(0.5f)));
        physics_fixture fixture(jobs);
        (void)fixture.spawn_ground();
        const ecs::entity base = fixture.spawn_box(math::vec3(0.0f, 0.5f, 0.0f), physics::motion_type::STATIC);
        const ecs::entity prop = fixture.create_at(math::vec3(0.0f, 2.5f, 0.0f));
        CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(prop));
        physics::convex_collider convex = {};
        convex.mesh = loaded.ref();
        convex.convexRadius = 0.02f;
        CONJURE_REQUIRE_OK(fixture.world.add<physics::convex_collider>(prop, convex));
        fixture.run_steps(180);
        REQUIRE(fixture.physics.has_body(prop));
        CHECK(fixture.position_of(prop).y == doctest::Approx(1.5f).epsilon(0.02));
        CHECK(fixture.position_of(base).y == doctest::Approx(0.5f));
        CHECK(fixture.physics.stats().shapeCacheEntries >= 2);

        // Reloading the asset marks the body for a shape rebuild; the body survives.
        fixture.physics.on_asset_reloaded(loaded.id);
        fixture.run_steps(2);
        CHECK(fixture.physics.has_body(prop));
        CHECK(fixture.position_of(prop).y == doctest::Approx(1.5f).epsilon(0.02));
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("regression - code sweep F058 a convex collider edited on a live body rebuilds its shape") {
        core::jobs::job_system jobs = {};
        const loaded_mesh loaded(box_mesh(math::vec3(0.5f)));
        physics::physics_settings settings = test_settings();
        settings.gravity = math::vec3(0.0f);
        physics_fixture fixture(jobs, settings);
        const ecs::entity prop = fixture.create_at(math::vec3(0.0f, 5.0f, 0.0f));
        CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(prop));
        physics::convex_collider convex = {};
        convex.mesh = loaded.ref();
        CONJURE_REQUIRE_OK(fixture.world.add<physics::convex_collider>(prop, convex));
        fixture.run_step();
        REQUIRE(fixture.physics.has_body(prop));
        std::array<ecs::entity, 2> out = {};
        CHECK(fixture.physics.overlap_sphere(math::vec3(0.0f, 5.0f, 0.0f), 0.05f, out) == 1);
        CHECK(fixture.physics.overlap_sphere(math::vec3(3.0f, 5.0f, 0.0f), 0.05f, out) == 0);

        // The hull moves within its entity: the body stays, its shape is the hull at the new offset.
        physics::convex_collider *edited = fixture.world.get<physics::convex_collider>(prop);
        REQUIRE(edited != nullptr);
        edited->offset = math::vec3(3.0f, 0.0f, 0.0f);
        fixture.run_step();
        CHECK(fixture.physics.overlap_sphere(math::vec3(0.0f, 5.0f, 0.0f), 0.05f, out) == 0);
        CHECK(fixture.physics.overlap_sphere(math::vec3(3.0f, 5.0f, 0.0f), 0.05f, out) == 1);
        CHECK(fixture.physics.body_count() == 1);
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("regression - code sweep F058 a mesh collider edited on a live body rebuilds its shape") {
        // The mesh of a level piece is swapped for another, on a static body and on colliders alone.
        core::jobs::job_system jobs = {};
        const loaded_mesh small(box_mesh(math::vec3(0.5f)));
        const loaded_mesh large(box_mesh(math::vec3(2.0f)), core::uuid(0x5EEDu, 0x9u));
        physics_fixture fixture(jobs);
        const ecs::entity piece = fixture.create_at(math::vec3(0.0f, 5.0f, 0.0f));
        SUBCASE("a static body") {
            physics::rigid_body body = {};
            body.motionType = physics::motion_type::STATIC;
            CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(piece, body));
        }
        SUBCASE("colliders without a rigid_body") {
        }
        physics::mesh_collider collider = {};
        collider.mesh = small.ref();
        CONJURE_REQUIRE_OK(fixture.world.add<physics::mesh_collider>(piece, collider));
        fixture.run_step();
        REQUIRE(fixture.physics.has_body(piece));
        // Probes across the top face of each box, their centres outside: a triangle mesh is seen from its front.
        const math::vec3 onSmall = math::vec3(0.0f, 5.55f, 0.0f);
        const math::vec3 onLarge = math::vec3(0.0f, 7.05f, 0.0f);
        std::array<ecs::entity, 2> out = {};
        REQUIRE(fixture.physics.overlap_sphere(onSmall, 0.1f, out) == 1);
        REQUIRE(fixture.physics.overlap_sphere(onLarge, 0.1f, out) == 0);

        physics::mesh_collider *edited = fixture.world.get<physics::mesh_collider>(piece);
        REQUIRE(edited != nullptr);
        edited->mesh = large.ref();
        fixture.run_step();
        CHECK(fixture.physics.overlap_sphere(onSmall, 0.1f, out) == 0);
        CHECK(fixture.physics.overlap_sphere(onLarge, 0.1f, out) == 1);

        // And it becomes a trigger: a query leaves it out unless it asks for triggers.
        edited = fixture.world.get<physics::mesh_collider>(piece);
        REQUIRE(edited != nullptr);
        edited->isTrigger = true;
        fixture.run_step();
        CHECK(fixture.physics.overlap_sphere(onLarge, 0.1f, out) == 0);
        physics::query_filter withTriggers = {};
        withTriggers.includeTriggers = true;
        CHECK(fixture.physics.overlap_sphere(onLarge, 0.1f, out, withTriggers) == 1);
        CHECK(fixture.physics.body_count() == 1);
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("regression - code sweep F058 a convex collider's asset and radius edited on a live body arrive") {
        core::jobs::job_system jobs = {};
        const loaded_mesh small(box_mesh(math::vec3(0.5f)));
        const loaded_mesh large(box_mesh(math::vec3(2.0f)), core::uuid(0x5EEDu, 0x9u));
        const loaded_mesh lengthwise(box_mesh(math::vec3(0.25f, 0.25f, 1.5f)), core::uuid(0x5EEDu, 0xAu));
        physics::physics_settings settings = test_settings();
        settings.gravity = math::vec3(0.0f);
        physics_fixture fixture(jobs, settings);
        const ecs::entity prop = fixture.create_at(math::vec3(0.0f, 5.0f, 0.0f));
        CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(prop));
        physics::convex_collider convex = {};
        convex.mesh = small.ref();
        convex.convexRadius = 0.0f;
        CONJURE_REQUIRE_OK(fixture.world.add<physics::convex_collider>(prop, convex));
        fixture.run_step();
        REQUIRE(fixture.physics.has_body(prop));
        std::array<ecs::entity, 2> out = {};
        physics::convex_collider *edited = fixture.world.get<physics::convex_collider>(prop);
        REQUIRE(edited != nullptr);

        SUBCASE("the asset") {
            const math::vec3 inLarge = math::vec3(0.0f, 5.0f, 1.8f);
            REQUIRE(fixture.physics.overlap_sphere(inLarge, 0.05f, out) == 0);
            edited->mesh = large.ref();
            fixture.run_step();
            CHECK(fixture.physics.overlap_sphere(inLarge, 0.05f, out) == 1);
        }
        SUBCASE("the convex radius") {
            // A point just inside a corner of the sharp box, 0.85 m from the centre along the diagonal. A hull
            // with a radius is rounded there. Jolt keeps the rounded hull within 0.05 m of the sharp one
            // whatever radius is asked for, so the corner's surface moves in from 0.87 m to 0.82 m.
            const math::vec3 inCorner = math::vec3(0.0f, 5.0f, 0.0f) + math::vec3(0.49f);
            REQUIRE(fixture.physics.overlap_sphere(inCorner, 0.01f, out) == 1);
            edited->convexRadius = 0.2f;
            fixture.run_step();
            CHECK(fixture.physics.overlap_sphere(inCorner, 0.01f, out) == 0);
        }
        SUBCASE("the rotation") {
            // A hull that is long along z, turned a quarter about y: its far end lies on the x axis afterwards.
            edited->mesh = lengthwise.ref();
            fixture.run_step();
            const math::vec3 alongZ = math::vec3(0.0f, 5.0f, 1.3f);
            const math::vec3 alongX = math::vec3(1.3f, 5.0f, 0.0f);
            REQUIRE(fixture.physics.overlap_sphere(alongZ, 0.05f, out) == 1);
            REQUIRE(fixture.physics.overlap_sphere(alongX, 0.05f, out) == 0);
            edited = fixture.world.get<physics::convex_collider>(prop);
            REQUIRE(edited != nullptr);
            edited->rotation = math::quat(0.70710678f, 0.0f, 0.70710678f, 0.0f);
            fixture.run_step();
            CHECK(fixture.physics.overlap_sphere(alongZ, 0.05f, out) == 0);
            CHECK(fixture.physics.overlap_sphere(alongX, 0.05f, out) == 1);
        }
        SUBCASE("the trigger flag") {
            // A query leaves triggers out unless it asks for them.
            const math::vec3 centre = math::vec3(0.0f, 5.0f, 0.0f);
            REQUIRE(fixture.physics.overlap_sphere(centre, 0.05f, out) == 1);
            edited->isTrigger = true;
            fixture.run_step();
            CHECK(fixture.physics.overlap_sphere(centre, 0.05f, out) == 0);
        }
        CHECK(fixture.physics.has_body(prop));
        CHECK(fixture.physics.body_count() == 1);
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("regression - code sweep F058 a collider whose asset is cleared on a live body takes the body away") {
        // No asset is an authored state like any other: the entity ends as one made this way would, without a
        // body and parked, not with the shape of the asset it no longer names.
        core::jobs::job_system jobs = {};
        const loaded_mesh loaded(box_mesh(math::vec3(0.5f)));
        physics::physics_settings settings = test_settings();
        settings.gravity = math::vec3(0.0f);
        physics_fixture fixture(jobs, settings);
        const ecs::entity prop = fixture.create_at(math::vec3(0.0f, 5.0f, 0.0f));
        bool convex = false;
        const auto with_mesh = [&]() {
            physics::mesh_collider collider = {};
            collider.mesh = loaded.ref();
            CONJURE_REQUIRE_OK(fixture.world.add<physics::mesh_collider>(prop, collider));
        };
        const auto with_body = [&](physics::motion_type motion) {
            physics::rigid_body body = {};
            body.motionType = motion;
            CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(prop, body));
        };
        SUBCASE("a mesh_collider without a rigid_body") {
            with_mesh();
        }
        SUBCASE("a static body's mesh_collider") {
            with_body(physics::motion_type::STATIC);
            with_mesh();
        }
        SUBCASE("a kinematic body's mesh_collider") {
            with_body(physics::motion_type::KINEMATIC);
            with_mesh();
        }
        SUBCASE("a dynamic body's convex_collider") {
            convex = true;
            with_body(physics::motion_type::DYNAMIC);
            physics::convex_collider collider = {};
            collider.mesh = loaded.ref();
            CONJURE_REQUIRE_OK(fixture.world.add<physics::convex_collider>(prop, collider));
        }
        const auto name_asset = [&](const assets::asset_ref<physics::collision_mesh_asset> &asset) {
            if (convex) {
                physics::convex_collider *collider = fixture.world.get<physics::convex_collider>(prop);
                REQUIRE(collider != nullptr);
                collider->mesh = asset;
            } else {
                physics::mesh_collider *collider = fixture.world.get<physics::mesh_collider>(prop);
                REQUIRE(collider != nullptr);
                collider->mesh = asset;
            }
        };
        // A probe across the top face, its centre outside: a triangle mesh is a surface, seen from its front.
        const math::vec3 onTop = math::vec3(0.0f, 5.55f, 0.0f);
        std::array<ecs::entity, 2> out = {};
        testing::log_capture logs = {};
        fixture.run_step();
        REQUIRE(fixture.physics.has_body(prop));
        REQUIRE(fixture.physics.overlap_sphere(onTop, 0.1f, out) == 1);

        name_asset({});
        fixture.run_steps(3);
        CHECK_FALSE(fixture.physics.has_body(prop));
        CHECK(fixture.physics.overlap_sphere(onTop, 0.1f, out) == 0);
        CHECK(fixture.physics.body_count() == 0);
        CHECK(fixture.physics.stats().bodiesWithoutShape == 1);
        CHECK(logs.count(core::log_level::WARN) == 0);

        // And like such an entity it gets a body when its collider names an asset again.
        name_asset(loaded.ref());
        fixture.run_step();
        CHECK(fixture.physics.has_body(prop));
        CHECK(fixture.physics.overlap_sphere(onTop, 0.1f, out) == 1);
        CHECK(fixture.physics.stats().bodiesWithoutShape == 0);
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("regression - code sweep F058 a body that goes with its collider's asset ends its contacts") {
        // What rests on a body that goes is not woken (a limit of its own), so sleeping is off here.
        core::jobs::job_system jobs = {};
        const loaded_mesh loaded(box_mesh(math::vec3(2.0f, 0.5f, 2.0f)));
        physics::physics_settings settings = test_settings();
        settings.allowSleeping = false;
        physics_fixture fixture(jobs, settings);
        const ecs::entity floor = fixture.create_at(math::vec3(0.0f, -0.5f, 0.0f));
        physics::mesh_collider slab = {};
        slab.mesh = loaded.ref();
        CONJURE_REQUIRE_OK(fixture.world.add<physics::mesh_collider>(floor, slab));
        const ecs::entity box = fixture.spawn_box(math::vec3(0.0f, 0.5f, 0.0f));
        fixture.run_steps(30);
        REQUIRE(fixture.position_of(box).y == doctest::Approx(0.5f).epsilon(0.02));

        physics::mesh_collider *collider = fixture.world.get<physics::mesh_collider>(floor);
        REQUIRE(collider != nullptr);
        collider->mesh = {};
        u32 exits = 0;
        for (u32 step = 0; step < 30; ++step) {
            fixture.run_step();
            for (const physics::contact_event &event : fixture.physics.contact_events()) {
                if (event.kind == physics::contact_kind::EXIT && involves(event, floor, box)) {
                    ++exits;
                }
            }
        }
        CHECK(exits == 1);
        CHECK_FALSE(fixture.physics.has_body(floor));
        CHECK(fixture.position_of(box).y < 0.0f);
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("regression - code sweep F061 a body that could not be built is tried again when its asset reloads") {
        core::jobs::job_system jobs = {};
        const loaded_mesh loaded(box_mesh(math::vec3(0.5f)));
        physics_fixture fixture(jobs);
        const ecs::entity prop = fixture.create_at(math::vec3(0.0f, 2.0f, 0.0f));
        CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(prop));
        physics::mesh_collider mesh = {};
        mesh.mesh = loaded.ref();
        CONJURE_REQUIRE_OK(fixture.world.add<physics::mesh_collider>(prop, mesh));
        testing::log_capture logs = {};
        fixture.run_steps(30);
        CHECK(warnings_with(logs, "UNSUPPORTED_SHAPE_FOR_MOTION") == 1);
        CHECK_FALSE(fixture.physics.has_body(prop));

        // The asset its collider names reloaded: one more attempt, with the same end.
        fixture.physics.on_asset_reloaded(loaded.id);
        fixture.run_steps(30);
        CHECK(warnings_with(logs, "UNSUPPORTED_SHAPE_FOR_MOTION") == 2);
        // Another asset's reload is not its business.
        fixture.physics.on_asset_reloaded(core::uuid(9, 9));
        fixture.run_steps(5);
        CHECK(warnings_with(logs, "UNSUPPORTED_SHAPE_FOR_MOTION") == 2);
        CHECK(fixture.physics.stats().bodiesWithoutShape == 1);
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("regression - code sweep F061 an entity parked for a hull Jolt refuses is tried again at a reload") {
        core::jobs::job_system jobs = {};
        const loaded_mesh sliver(sliver_mesh(), core::uuid(0x5EEDu, 0x8u));
        physics_fixture fixture(jobs);
        const ecs::entity prop = fixture.create_at(math::vec3(0.0f, 2.0f, 0.0f));
        CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(prop));
        physics::convex_collider convex = {};
        convex.mesh = sliver.ref();
        convex.convexRadius = 0.0f;
        CONJURE_REQUIRE_OK(fixture.world.add<physics::convex_collider>(prop, convex));
        testing::log_capture logs = {};
        fixture.run_steps(30);
        // Refused once, then parked.
        REQUIRE(warnings_with(logs, "convex hull") == 1);
        CHECK(logs.contains("Box Collider"));
        CHECK(logs.contains(sliver.id.to_string()));
        CHECK_FALSE(fixture.physics.has_body(prop));
        CHECK(fixture.physics.stats().bodiesWithoutShape == 1);

        fixture.physics.on_asset_reloaded(sliver.id);
        fixture.run_steps(30);
        CHECK(warnings_with(logs, "convex hull") == 2);
        fixture.physics.on_asset_reloaded(core::uuid(9, 9));
        fixture.run_steps(5);
        CHECK(warnings_with(logs, "convex hull") == 2);
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("regression - code sweep F061 a live body whose new hull Jolt refuses is tried again at a reload") {
        // The body keeps the hull it has, and the asset to wait for is the one its collider names now.
        core::jobs::job_system jobs = {};
        const loaded_mesh box(box_mesh(math::vec3(0.5f)));
        const loaded_mesh sliver(sliver_mesh(), core::uuid(0x5EEDu, 0x8u));
        physics::physics_settings settings = test_settings();
        settings.gravity = math::vec3(0.0f);
        physics_fixture fixture(jobs, settings);
        const ecs::entity prop = fixture.create_at(math::vec3(0.0f, 5.0f, 0.0f));
        CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(prop));
        physics::convex_collider convex = {};
        convex.mesh = box.ref();
        convex.convexRadius = 0.0f;
        CONJURE_REQUIRE_OK(fixture.world.add<physics::convex_collider>(prop, convex));
        testing::log_capture logs = {};
        fixture.run_step();
        REQUIRE(fixture.physics.has_body(prop));
        const math::vec3 inside = math::vec3(0.0f, 5.0f, 0.0f);
        std::array<ecs::entity, 2> out = {};
        REQUIRE(fixture.physics.overlap_sphere(inside, 0.05f, out) == 1);

        physics::convex_collider *edited = fixture.world.get<physics::convex_collider>(prop);
        REQUIRE(edited != nullptr);
        edited->mesh = sliver.ref();
        fixture.run_steps(30);
        // Refused once, not every step, and the body keeps the box.
        REQUIRE(warnings_with(logs, "convex hull") == 1);
        CHECK(fixture.physics.has_body(prop));
        CHECK(fixture.physics.overlap_sphere(inside, 0.05f, out) == 1);
        CHECK(fixture.physics.stats().bodiesWithoutShape == 0);

        // The asset its collider names reloaded: one more attempt.
        fixture.physics.on_asset_reloaded(sliver.id);
        fixture.run_steps(30);
        CHECK(warnings_with(logs, "convex hull") == 2);
        // The asset the hull it still has came from is no longer its business.
        fixture.physics.on_asset_reloaded(box.id);
        fixture.run_steps(5);
        CHECK(warnings_with(logs, "convex hull") == 2);
        CHECK(fixture.physics.has_body(prop));
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("regression - code sweep F061 a body that could not be built gets one when what stopped it changes") {
        core::jobs::job_system jobs = {};
        const loaded_mesh loaded(box_mesh(math::vec3(0.5f)));
        physics::physics_settings settings = test_settings();
        settings.gravity = math::vec3(0.0f);
        physics_fixture fixture(jobs, settings);
        const ecs::entity prop = fixture.create_at(math::vec3(0.0f, 2.0f, 0.0f));
        physics::mesh_collider mesh = {};
        mesh.mesh = loaded.ref();
        testing::log_capture logs = {};

        SUBCASE("a dynamic body of a mesh alone is made static") {
            CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(prop));
            CONJURE_REQUIRE_OK(fixture.world.add<physics::mesh_collider>(prop, mesh));
            fixture.run_steps(3);
            REQUIRE_FALSE(fixture.physics.has_body(prop));
            REQUIRE(fixture.physics.stats().bodiesWithoutShape == 1);
            physics::rigid_body *body = fixture.world.get<physics::rigid_body>(prop);
            REQUIRE(body != nullptr);
            body->motionType = physics::motion_type::STATIC;
        }
        SUBCASE("a dynamic body of a mesh alone loses its rigid_body") {
            CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(prop));
            CONJURE_REQUIRE_OK(fixture.world.add<physics::mesh_collider>(prop, mesh));
            fixture.run_steps(3);
            REQUIRE_FALSE(fixture.physics.has_body(prop));
            REQUIRE(fixture.physics.stats().bodiesWithoutShape == 1);
            CONJURE_REQUIRE_OK(fixture.world.remove<physics::rigid_body>(prop));
        }
        SUBCASE("a convex collider is given its mesh") {
            CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(prop));
            CONJURE_REQUIRE_OK(fixture.world.add<physics::convex_collider>(prop));
            fixture.run_steps(3);
            REQUIRE_FALSE(fixture.physics.has_body(prop));
            REQUIRE(fixture.physics.stats().bodiesWithoutShape == 1);
            physics::convex_collider *convex = fixture.world.get<physics::convex_collider>(prop);
            REQUIRE(convex != nullptr);
            convex->mesh = loaded.ref();
        }
        SUBCASE("a rigid_body alone is given a collider") {
            CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(prop));
            fixture.run_steps(3);
            REQUIRE_FALSE(fixture.physics.has_body(prop));
            REQUIRE(fixture.physics.stats().bodiesWithoutShape == 1);
            CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(prop));
        }
        fixture.run_step();
        CHECK(fixture.physics.has_body(prop));
        CHECK(fixture.physics.stats().bodiesWithoutShape == 0);
        // The top face of the half-metre box each of them makes.
        std::array<ecs::entity, 2> out = {};
        CHECK(fixture.physics.overlap_sphere(math::vec3(0.0f, 2.5f, 0.0f), 0.1f, out) == 1);
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("regression - code sweep F412 a mesh body made dynamic or no longer dynamic gets its new shape") {
        core::jobs::job_system jobs = {};
        // A plate one unit wide, two units to the side of the entity: only the mesh_collider is there.
        const std::array<math::vec3, 4> positions = {
            math::vec3(2.0f, 0.0f, -1.0f),
            math::vec3(4.0f, 0.0f, -1.0f),
            math::vec3(4.0f, 0.0f, 1.0f),
            math::vec3(2.0f, 0.0f, 1.0f),
        };
        // Counter-clockwise seen from above, so a ray from above meets the front face.
        const std::array<u32, 6> indices = {0, 2, 1, 0, 3, 2};
        const core::result<physics::collision_mesh_asset> geometry = physics::collision_mesh_asset::from_geometry(
          positions,
          indices
        );
        CONJURE_REQUIRE_OK(geometry);
        const loaded_mesh loaded(geometry.value());
        physics::physics_settings settings = test_settings();
        settings.allowSleeping = false;
        physics_fixture fixture(jobs, settings);
        const ecs::entity prop = fixture.create_at(math::vec3(0.0f, 5.0f, 0.0f));
        physics::mesh_collider plate = {};
        plate.mesh = loaded.ref();
        const auto plate_hit = [&] {
            math::ray ray = {};
            ray.origin = math::vec3(3.0f, 20.0f, 0.0f);
            ray.direction = math::vec3(0.0f, -1.0f, 0.0f);
            const std::optional<physics::raycast_hit> hit = fixture.physics.raycast(ray, 100.0f);
            return hit.has_value() && hit->entity == prop;
        };
        const auto ball_hit = [&] {
            math::ray ray = {};
            ray.origin = math::vec3(0.0f, 20.0f, 0.0f);
            ray.direction = math::vec3(0.0f, -1.0f, 0.0f);
            const std::optional<physics::raycast_hit> hit = fixture.physics.raycast(ray, 100.0f);
            return hit.has_value() && hit->entity == prop;
        };
        const auto set_motion = [&](physics::motion_type motion) {
            physics::rigid_body *body = fixture.world.get<physics::rigid_body>(prop);
            REQUIRE(body != nullptr);
            body->motionType = motion;
        };
        testing::log_capture logs = {};

        SUBCASE("a kinematic body of a mesh and a sphere made dynamic drops the mesh and falls") {
            physics::rigid_body body = {};
            body.motionType = physics::motion_type::KINEMATIC;
            CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(prop, body));
            CONJURE_REQUIRE_OK(fixture.world.add<physics::mesh_collider>(prop, plate));
            CONJURE_REQUIRE_OK(fixture.world.add<physics::sphere_collider>(prop));
            fixture.run_steps(2);
            REQUIRE(plate_hit());
            REQUIRE(ball_hit());
            REQUIRE(warnings_with(logs, "UNSUPPORTED_SHAPE_FOR_MOTION") == 0);
            set_motion(physics::motion_type::DYNAMIC);
            fixture.run_step();
            CHECK(fixture.physics.has_body(prop));
            CHECK_FALSE(plate_hit());
            CHECK(ball_hit());
            fixture.run_steps(30);
            CHECK(fixture.position_of(prop).y < 4.5f);
            CHECK(warnings_with(logs, "UNSUPPORTED_SHAPE_FOR_MOTION") == 1);
            CHECK(fixture.physics.stats().bodiesWithoutShape == 0);
        }
        SUBCASE("a kinematic body of a mesh alone made dynamic has no body until it is kinematic again") {
            physics::rigid_body body = {};
            body.motionType = physics::motion_type::KINEMATIC;
            CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(prop, body));
            CONJURE_REQUIRE_OK(fixture.world.add<physics::mesh_collider>(prop, plate));
            fixture.run_steps(2);
            REQUIRE(plate_hit());
            set_motion(physics::motion_type::DYNAMIC);
            fixture.run_steps(5);
            CHECK_FALSE(fixture.physics.has_body(prop));
            CHECK_FALSE(plate_hit());
            CHECK(fixture.physics.stats().bodiesWithoutShape == 1);
            CHECK(warnings_with(logs, "UNSUPPORTED_SHAPE_FOR_MOTION") == 1);
            set_motion(physics::motion_type::KINEMATIC);
            fixture.run_step();
            CHECK(fixture.physics.has_body(prop));
            CHECK(plate_hit());
            CHECK(fixture.physics.stats().bodiesWithoutShape == 0);
        }
        SUBCASE("a dynamic body of a mesh and a sphere made static gets the mesh") {
            physics::rigid_body body = {};
            body.gravityFactor = 0.0f;
            CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(prop, body));
            CONJURE_REQUIRE_OK(fixture.world.add<physics::mesh_collider>(prop, plate));
            CONJURE_REQUIRE_OK(fixture.world.add<physics::sphere_collider>(prop));
            fixture.run_steps(2);
            REQUIRE_FALSE(plate_hit());
            REQUIRE(ball_hit());
            REQUIRE(warnings_with(logs, "UNSUPPORTED_SHAPE_FOR_MOTION") == 1);
            set_motion(physics::motion_type::STATIC);
            fixture.run_step();
            CHECK(fixture.physics.has_body(prop));
            CHECK(plate_hit());
            CHECK(ball_hit());
            CHECK(warnings_with(logs, "UNSUPPORTED_SHAPE_FOR_MOTION") == 1);
        }
        SUBCASE("a dynamic body of a mesh and a sphere made kinematic gets the mesh") {
            physics::rigid_body body = {};
            body.gravityFactor = 0.0f;
            CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(prop, body));
            CONJURE_REQUIRE_OK(fixture.world.add<physics::mesh_collider>(prop, plate));
            CONJURE_REQUIRE_OK(fixture.world.add<physics::sphere_collider>(prop));
            fixture.run_steps(2);
            REQUIRE_FALSE(plate_hit());
            set_motion(physics::motion_type::KINEMATIC);
            fixture.run_step();
            CHECK(plate_hit());
            CHECK(ball_hit());
        }
        SUBCASE("a kinematic body made dynamic while a collider waits for its asset is built once it is loaded") {
            physics::rigid_body body = {};
            body.motionType = physics::motion_type::KINEMATIC;
            CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(prop, body));
            CONJURE_REQUIRE_OK(fixture.world.add<physics::mesh_collider>(prop, plate));
            fixture.run_steps(2);
            REQUIRE(plate_hit());
            physics::convex_collider convex = {};
            convex.mesh = assets::asset_ref<physics::collision_mesh_asset>(core::uuid(3, 4));
            CONJURE_REQUIRE_OK(fixture.world.add<physics::convex_collider>(prop, convex));
            fixture.run_steps(2);
            REQUIRE(fixture.physics.has_body(prop));
            set_motion(physics::motion_type::DYNAMIC);
            fixture.run_steps(3);
            // No body is better than a dynamic one with a mesh in its shape.
            CHECK_FALSE(fixture.physics.has_body(prop));
            CHECK_FALSE(plate_hit());
            CHECK(fixture.physics.stats().bodiesWithoutShape == 1);
        }
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("collision_mesh_asset - a collider on an unloaded asset keeps the body pending") {
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        const ecs::entity prop = fixture.create_at(math::vec3(0.0f, 2.0f, 0.0f));
        CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(prop));
        physics::convex_collider convex = {};
        convex.mesh = assets::asset_ref<physics::collision_mesh_asset>(core::uuid(3, 4));
        CONJURE_REQUIRE_OK(fixture.world.add<physics::convex_collider>(prop, convex));
        fixture.run_steps(3);
        CHECK_FALSE(fixture.physics.has_body(prop));
        CHECK(fixture.physics.stats().bodiesWithoutShape == 1);
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("regression - #349 an entity that waits for a collider asset is drawn where it is moved to") {
        // An entity whose collider names an asset that is not loaded stays in the list of pending bodies. It
        // used to carry the interpolated_transform its rigid_body brought, filled where the entity was then, and
        // what is drawn comes from that component alone: it was drawn there while it waited, and until the
        // first pull of the body it got at last.
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = test_settings();
        settings.gravity = math::vec3(0.0f);
        const loaded_mesh hull(box_mesh(math::vec3(0.5f)));
        physics_fixture fixture(jobs, settings);
        drawn_poses drawn(fixture);
        const ecs::entity prop = drawn.create_at(math::vec3(0.0f, 2.0f, 0.0f));
        CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(prop));
        physics::convex_collider convex = {};
        convex.mesh = assets::asset_ref<physics::collision_mesh_asset>(core::uuid(3, 4));
        CONJURE_REQUIRE_OK(fixture.world.add<physics::convex_collider>(prop, convex));
        fixture.run_steps(2);
        REQUIRE_FALSE(fixture.physics.has_body(prop));
        REQUIRE(fixture.physics.stats().bodiesWithoutShape == 1);
        CHECK_FALSE(fixture.world.has<scene::interpolated_transform>(prop));
        drawn.move_to(prop, math::vec3(6.0f, 2.0f, 0.0f));
        CHECK(drawn.draw(prop).x == doctest::Approx(6.0f));
        fixture.run_steps(2);
        CHECK(drawn.draw(prop).x == doctest::Approx(6.0f));

        // The asset arrives. The body is made where the entity is and is drawn there from the push that
        // makes it, before its first pull too: nothing interpolates from where the entity once was.
        physics::convex_collider *waiting = fixture.world.get<physics::convex_collider>(prop);
        REQUIRE(waiting != nullptr);
        waiting->mesh = hull.ref();
        fixture.physics.push_transforms(STEP);
        REQUIRE(fixture.physics.has_body(prop));
        const ecs::world &seen = fixture.world;
        const scene::interpolated_transform *poses = seen.get<scene::interpolated_transform>(prop);
        REQUIRE(poses != nullptr);
        CHECK(poses->previous.position.x == doctest::Approx(6.0f));
        CHECK(poses->current.position.x == doctest::Approx(6.0f));
        CHECK(drawn.draw(prop, 0.0f).x == doctest::Approx(6.0f));
        CHECK(drawn.draw(prop, 1.0f).x == doctest::Approx(6.0f));
        fixture.physics.step(STEP);
        fixture.physics.pull_transforms();
        fixture.physics.collect_contact_events();
        CHECK(drawn.draw(prop, 0.5f).x == doctest::Approx(6.0f));
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("regression - #349 an entity turned STATIC while it waits for an asset is drawn where it is") {
        // The rigid_body arrived DYNAMIC and brought interpolated_transform, and the switch to STATIC came
        // before the first push. The push that found no asset left the component there, as its owner's.
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        drawn_poses drawn(fixture);
        const ecs::entity prop = drawn.create_at(math::vec3(0.0f, 2.0f, 0.0f));
        CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(prop));
        physics::rigid_body *body = fixture.world.get<physics::rigid_body>(prop);
        REQUIRE(body != nullptr);
        body->motionType = physics::motion_type::STATIC;
        physics::convex_collider convex = {};
        convex.mesh = assets::asset_ref<physics::collision_mesh_asset>(core::uuid(3, 4));
        CONJURE_REQUIRE_OK(fixture.world.add<physics::convex_collider>(prop, convex));
        fixture.run_steps(2);
        REQUIRE_FALSE(fixture.physics.has_body(prop));
        CHECK_FALSE(fixture.world.has<scene::interpolated_transform>(prop));
        drawn.move_to(prop, math::vec3(6.0f, 2.0f, 0.0f));
        CHECK(drawn.draw(prop).x == doctest::Approx(6.0f));
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE(
      "collision_mesh_asset - a compound with one unloaded asset stays pending instead of building without it"
    ) {
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = test_settings();
        settings.gravity = math::vec3(0.0f);
        physics_fixture fixture(jobs, settings);
        physics::convex_collider unloaded = {};
        unloaded.mesh = assets::asset_ref<physics::collision_mesh_asset>(core::uuid(3, 4));

        SUBCASE("a new body waits for the asset") {
            const ecs::entity prop = fixture.create_at(math::vec3(0.0f, 2.0f, 0.0f));
            CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(prop));
            CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(prop));
            CONJURE_REQUIRE_OK(fixture.world.add<physics::convex_collider>(prop, unloaded));
            fixture.run_steps(3);
            CHECK_FALSE(fixture.physics.has_body(prop));
            CHECK(fixture.physics.stats().bodiesWithoutShape == 1);
        }
        SUBCASE("an existing body keeps its shape until the asset loads") {
            const ecs::entity box = fixture.spawn_box(math::vec3(0.0f, 2.0f, 0.0f));
            fixture.run_step();
            REQUIRE(fixture.physics.has_body(box));
            unloaded.offset = math::vec3(2.0f, 0.0f, 0.0f);
            CONJURE_REQUIRE_OK(fixture.world.add<physics::convex_collider>(box, unloaded));
            fixture.run_steps(3);
            CHECK(fixture.physics.has_body(box));
            std::array<ecs::entity, 2> out = {};
            CHECK(fixture.physics.overlap_sphere(math::vec3(0.0f, 2.0f, 0.0f), 0.1f, out) == 1);
            CHECK(out[0] == box);
        }
        SUBCASE("a body waiting for an asset logs no collider warning") {
            testing::log_capture logs = {};
            const ecs::entity prop = fixture.create_at(math::vec3(0.0f, 2.0f, 0.0f));
            CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(prop));
            physics::box_collider trigger = {};
            trigger.isTrigger = true;
            CONJURE_REQUIRE_OK(fixture.world.add<physics::box_collider>(prop, trigger));
            CONJURE_REQUIRE_OK(fixture.world.add<physics::convex_collider>(prop, unloaded));
            fixture.run_steps(5);
            CHECK_FALSE(logs.contains(core::log_level::WARN, "MIXED_TRIGGER_FLAGS"));
            CHECK_FALSE(fixture.physics.has_body(prop));
        }
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE(
      "collision_mesh_asset - a rigid_body with mass 0 on a mesh_collider creates its body without a mass assert"
    ) {
        // A mesh has no volume to derive a mass from, and Jolt builds motion properties for every body a
        // rigid_body authors (it may change motion type later), static ones included.
        const loaded_mesh loaded(box_mesh(math::vec3(2.0f, 0.5f, 2.0f)));
        core::jobs::job_system jobs = {};
        physics_fixture fixture(jobs);
        testing::log_capture logs = {};
        logs.allow_errors();
        testing::expect_assert guard = {};
        std::array<ecs::entity, 2> bodies = {};
        const std::array<physics::motion_type, 2> motions = {
            physics::motion_type::STATIC,
            physics::motion_type::KINEMATIC
        };
        for (usize index = 0; index < bodies.size(); ++index) {
            bodies[index] = fixture.create_at(math::vec3(static_cast<f32>(index) * 10.0f, 0.0f, 0.0f));
            physics::rigid_body body = {};
            body.motionType = motions[index];
            body.mass = 0.0f;
            CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(bodies[index], body));
            physics::mesh_collider collider = {};
            collider.mesh = loaded.ref();
            CONJURE_REQUIRE_OK(fixture.world.add<physics::mesh_collider>(bodies[index], collider));
        }
        fixture.run_steps(2);
        CHECK(fixture.physics.has_body(bodies[0]));
        CHECK(fixture.physics.has_body(bodies[1]));

        // The kinematic one goes static and back: the motion properties it was created with stay usable.
        physics::rigid_body *kinematic = fixture.world.get<physics::rigid_body>(bodies[1]);
        REQUIRE(kinematic != nullptr);
        kinematic->motionType = physics::motion_type::STATIC;
        fixture.run_steps(2);
        kinematic = fixture.world.get<physics::rigid_body>(bodies[1]);
        REQUIRE(kinematic != nullptr);
        kinematic->motionType = physics::motion_type::KINEMATIC;
        fixture.run_steps(2);
        CHECK(fixture.physics.has_body(bodies[1]));
        CHECK(guard.count() == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
        CONJURE_CHECK_OK(fixture.physics.validate());
    }

    TEST_CASE("collision_mesh_asset - a static trigger made of a mesh reports the body that falls through it") {
        // A static trigger is a kinematic body to Jolt (code sweep F408), which needs a mass the mesh cannot
        // give it. With a mesh_collider alone the default mass of the implicit static body (1 kg) covers it;
        // next to a rigid_body without a mass the world falls back to 1 kg itself.
        const loaded_mesh loaded(box_mesh(math::vec3(2.0f, 0.5f, 2.0f)));
        core::jobs::job_system jobs = {};
        physics::physics_settings settings = test_settings();
        settings.allowSleeping = false;
        physics_fixture fixture(jobs, settings);
        testing::log_capture logs = {};
        logs.allow_errors();
        testing::expect_assert guard = {};
        const ecs::entity trigger = fixture.create_at(math::vec3(0.0f, 3.0f, 0.0f));
        SUBCASE("a mesh_collider alone") {}
        SUBCASE("a mesh_collider next to a static rigid_body without a mass") {
            physics::rigid_body body = {};
            body.motionType = physics::motion_type::STATIC;
            body.mass = 0.0f;
            CONJURE_REQUIRE_OK(fixture.world.add<physics::rigid_body>(trigger, body));
        }
        physics::mesh_collider collider = {};
        collider.mesh = loaded.ref();
        collider.isTrigger = true;
        CONJURE_REQUIRE_OK(fixture.world.add<physics::mesh_collider>(trigger, collider));
        const ecs::entity ball = fixture.spawn_sphere(math::vec3(0.0f, 6.0f, 0.0f), 0.25f);

        // A mesh is a surface: the ball enters at the top face of the box and again at the bottom face.
        trigger_tally tally = {};
        tally.trigger = trigger;
        tally.other = ball;
        for (u32 step = 0; step < 120; ++step) {
            CAPTURE(step);
            tally.run(fixture, 1);
            // Nothing else is reported: no pair but this one, and no solid contact.
            for (const physics::contact_event &event : fixture.physics.contact_events()) {
                CHECK(involves(event, trigger, ball));
                const bool isTriggerKind = event.kind == physics::contact_kind::TRIGGER_ENTER
                  || event.kind == physics::contact_kind::TRIGGER_EXIT;
                CHECK(isTriggerKind);
            }
        }
        CHECK(tally.enters >= 1);
        CHECK(tally.exits == tally.enters);
        // No response: the ball is far below the trigger.
        CHECK(fixture.position_of(ball).y < 0.0f);
        CHECK(fixture.position_of(trigger) == math::vec3(0.0f, 3.0f, 0.0f));
        CHECK(guard.count() == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
        CONJURE_CHECK_OK(fixture.physics.validate());
    }
}
