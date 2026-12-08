#include "conjure/testing/doctest.h"

#include "conjure/testing/headless_engine.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/stress_sample.h"
#include "conjure/testing/temp_directory.h"
#include "integration_engine_support.h"

#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_types.h"
#include "conjure/core/log.h"
#include "conjure/core/math/glm_types.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/view.h"
#include "conjure/ecs/world.h"
#include "conjure/physics/components.h"
#include "conjure/physics/physics_world.h"
#include "conjure/renderer/components.h"
#include "conjure/renderer/light.h"
#include "conjure/scene/components.h"
#include "engine/subsystems/renderer_components.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <string>
#include <vector>

// The functional check of samples/stress_test (W5-STRESS-TEST-B; timing is the benchmarks' business, never this
// case's, and the visual check is the sample opened in the editor). The sample's command file
// replays through an in-process headless editor over a staged copy of the sample; the saved scene then boots as the
// project's startup scene in a headless engine (physics on, the renderer on the null device, audio and scripting
// off) and must hold exactly what the file builds: 10,000 dynamic unit boxes with the committed cube mesh on a
// 100 x 100 grid of 2 m cells, one static ground, one camera and one directional light. Once the cube mesh has
// loaded, 120 frames at 1/60 s let the boxes drop the 0.25 m onto the ground; the project keeps every body awake
// (physics.allow_sleeping false), so each one must be awake and resting where it fell, straight down. No timing
// is measured here. The fixture's memory guard and log capture hold the engine run to no leak and no ERROR; the
// editor run has its own log capture.
//
// The structure is read before the first frame: every frame steps the physics, so after the mesh has loaded the
// boxes are already falling and only the authored scene still holds the exact grid positions.

using namespace conjure;
using namespace conjure::testing;

namespace {
    constexpr u32 GRID_SIDE = STRESS_SAMPLE_GRID_SIDE;
    constexpr u32 BOX_COUNT = STRESS_SAMPLE_BOX_COUNT;
    constexpr u32 ENTITY_COUNT = STRESS_SAMPLE_ENTITY_COUNT;
    constexpr i32 GRID_CENTRE_COLUMN = 50;
    constexpr f32 CELL_SIZE = 2.0f;
    constexpr f32 FIRST_ROW_Z = -2.0f;
    constexpr f32 SPAWN_HEIGHT = 0.75f;
    constexpr f32 BOX_HALF_EXTENT = 0.5f;
    constexpr f32 GROUND_HALF_WIDTH = 110.0f;       // x and z
    constexpr f32 GROUND_HALF_HEIGHT = 0.5f;

    constexpr u32 MESH_LOAD_FRAME_LIMIT = 32;
    constexpr u32 SETTLE_FRAMES = 120;
    constexpr f32 REST_HEIGHT_MIN = 0.49f;
    constexpr f32 REST_HEIGHT_MAX = 0.51f;
    constexpr f32 DRIFT_LIMIT = 0.01f;

    /// <summary>
    /// A dynamic box of the booted scene and the position the scene authored for it.
    /// </summary>
    struct authored_box {
        ecs::entity entity = ecs::NULL_ENTITY;
        math::vec3 position = math::vec3(0.0f);
    };

    [[nodiscard]] std::filesystem::path sample_directory() {
        return std::filesystem::path(CONJURE_INTEGRATION_STRESS_SAMPLE_DIR);
    }

    /// <summary>
    /// The uuid of the cube mesh, as the committed cube.gltf.meta records it (the uuid the command file names).
    /// </summary>
    [[nodiscard]] assets::asset_id cube_mesh_id() {
        const core::result<assets::asset_id> id = stress_sample_mesh_id(sample_directory());
        REQUIRE_MESSAGE(id.has_value(), describe_error(id));
        return id.value();
    }

    /// <summary>
    /// Copies the sample into 'destination' without the scenes a replay in place may have left behind (the
    /// stage already leaves out .conjure and the commands folder) and returns the staged root.
    /// </summary>
    [[nodiscard]] std::filesystem::path stage_project(const std::filesystem::path &destination) {
        const core::result<std::filesystem::path> staged = stage_stress_sample(sample_directory(), destination);
        REQUIRE_MESSAGE(staged.has_value(), describe_error(staged));
        return staged.value();
    }

    /// <summary>
    /// Replays the command file through a headless editor over 'project' (replay_stress_sample: trusted for this
    /// run, no protocol server, a scratch user configuration folder, a dotnet that does not exist) and requires
    /// every request to succeed with no ERROR logged. The helper shuts the editor down before it returns, so the
    /// engine that boots the result afterwards is the only one alive. A failed request stops the case here, naming
    /// the request, before a partly built scene can boot.
    /// </summary>
    void replay(const std::filesystem::path &project, const std::filesystem::path &userConfig) {
        log_capture logs = {};
        const core::result<stress_sample_replay> replayed =
          replay_stress_sample(sample_directory(), project, userConfig);
        REQUIRE_MESSAGE(replayed.has_value(), describe_error(replayed));
        const stress_sample_replay &result = replayed.value();
        REQUIRE(result.requestCount > 0);

        REQUIRE_MESSAGE(result.summary.failed == 0, result.output);
        CHECK(result.summary.executed == result.requestCount);
        CHECK(result.summary.succeeded == result.requestCount);
        CHECK(result.summary.exitCode == 0);
        CHECK(result.summary.firstFailedIndex == -1);
        CHECK(result.entityCount == ENTITY_COUNT);
    }

    /// <summary>
    /// Orders positions by z, then x, then y, so two sets of the same positions sort into the same sequence.
    /// </summary>
    [[nodiscard]] bool position_before(const math::vec3 &left, const math::vec3 &right) noexcept {
        if (left.z != right.z) {
            return left.z < right.z;
        }
        if (left.x != right.x) {
            return left.x < right.x;
        }
        return left.y < right.y;
    }

    /// <summary>
    /// The positions the command file authors, sorted: ((column - 50) * 2, 0.75, -2 - 2 * row) for each column and
    /// row of the grid. Every coordinate is a small integer or 0.75, so the editor's float arithmetic lands on
    /// exactly these values.
    /// </summary>
    [[nodiscard]] std::vector<math::vec3> expected_positions() {
        std::vector<math::vec3> positions = {};
        positions.reserve(BOX_COUNT);
        for (u32 row = 0; row < GRID_SIDE; ++row) {
            for (u32 column = 0; column < GRID_SIDE; ++column) {
                const f32 x = static_cast<f32>(static_cast<i32>(column) - GRID_CENTRE_COLUMN) * CELL_SIZE;
                const f32 z = FIRST_ROW_Z - static_cast<f32>(row) * CELL_SIZE;
                positions.emplace_back(x, SPAWN_HEIGHT, z);
            }
        }
        std::sort(positions.begin(), positions.end(), position_before);
        return positions;
    }

    [[nodiscard]] std::string describe(const math::vec3 &position) {
        return std::format("({}, {}, {})", position.x, position.y, position.z);
    }

    /// <summary>
    /// Checks the booted scene against what the command file builds and returns its dynamic boxes with their
    /// authored positions. Call before the first frame.
    /// </summary>
    [[nodiscard]] std::vector<authored_box> check_structure(ecs::world &world, const assets::asset_id &meshId) {
        CHECK(world.entity_count() == ENTITY_COUNT);

        std::vector<authored_box> boxes = {};
        boxes.reserve(BOX_COUNT);
        u32 staticBodies = 0;
        u32 otherBodies = 0;
        u32 wrongBoxes = 0;
        u32 wrongGrounds = 0;
        std::string firstWrongBox = {};
        const math::vec3 boxHalfExtents(BOX_HALF_EXTENT);
        const math::vec3 groundHalfExtents(GROUND_HALF_WIDTH, GROUND_HALF_HEIGHT, GROUND_HALF_WIDTH);
        world.view<
          const physics::rigid_body,
          const scene::local_transform,
          ecs::maybe<const physics::box_collider>,
          ecs::maybe<const renderer::mesh_renderer_component>,
          ecs::maybe<const scene::parent>
        >().for_each([&](
          ecs::entity entity,
          const physics::rigid_body &body,
          const scene::local_transform &local,
          const physics::box_collider *collider,
          const renderer::mesh_renderer_component *mesh,
          const scene::parent *parent
        ) {
            if (body.motionType == physics::motion_type::STATIC) {
                ++staticBodies;
                if (collider == nullptr || collider->halfExtents != groundHalfExtents) {
                    ++wrongGrounds;
                }
                return;
            }
            if (body.motionType != physics::motion_type::DYNAMIC) {
                ++otherBodies;
                return;
            }
            boxes.push_back(authored_box{entity, local.position});
            const bool isRoot = parent == nullptr || parent->value.is_null();
            const bool hasBox = collider != nullptr && collider->halfExtents == boxHalfExtents;
            const bool hasMesh = mesh != nullptr && mesh->mesh.id() == meshId;
            if (body.flags == physics::rigid_body_flags::NONE && isRoot && hasBox && hasMesh) {
                return;
            }
            ++wrongBoxes;
            if (firstWrongBox.empty()) {
                firstWrongBox = std::format(
                  "the box at {}: flags NONE {}, root {}, box collider of half extent 0.5 {}, cube mesh {}",
                  describe(local.position),
                  body.flags == physics::rigid_body_flags::NONE,
                  isRoot,
                  hasBox,
                  hasMesh
                );
            }
        });
        CHECK(boxes.size() == BOX_COUNT);
        CHECK_MESSAGE(wrongBoxes == 0, firstWrongBox);
        CHECK(staticBodies == 1);
        CHECK(wrongGrounds == 0);
        CHECK(otherBodies == 0);
        CHECK(world.view<const renderer::mesh_renderer_component>().entity_count() == BOX_COUNT + 1);

        u32 cameras = 0;
        u32 mainCameras = 0;
        world.view<const renderer::camera_component>().for_each(
          [&](ecs::entity, const renderer::camera_component &camera) {
              ++cameras;
              if (camera.isMain) {
                  ++mainCameras;
              }
          }
        );
        CHECK(cameras == 1);
        CHECK(mainCameras == 1);

        u32 lights = 0;
        u32 directionalLights = 0;
        world.view<const renderer::light_component>().for_each(
          [&](ecs::entity, const renderer::light_component &light) {
              ++lights;
              if (light.lightData.type == renderer::light_type::DIRECTIONAL) {
                  ++directionalLights;
              }
          }
        );
        CHECK(lights == 1);
        CHECK(directionalLights == 1);

        // The authored positions are exactly the grid, as a set.
        std::vector<math::vec3> actual = {};
        actual.reserve(boxes.size());
        for (const authored_box &box : boxes) {
            actual.push_back(box.position);
        }
        std::sort(actual.begin(), actual.end(), position_before);
        const std::vector<math::vec3> expected = expected_positions();
        REQUIRE(actual.size() == expected.size());
        const auto mismatch = std::mismatch(actual.begin(), actual.end(), expected.begin());
        CHECK_MESSAGE(
          mismatch.first == actual.end(),
          "sorted position ", mismatch.first - actual.begin(), " is ",
          mismatch.first == actual.end() ? std::string() : describe(*mismatch.first),
          ", expected ", mismatch.second == expected.end() ? std::string() : describe(*mismatch.second)
        );
        return boxes;
    }

    /// <summary>
    /// Checks that every box is awake and rests on the ground straight below where the scene authored it.
    /// </summary>
    void check_settled(const ecs::world &world, const std::vector<authored_box> &boxes) {
        u32 missing = 0;
        u32 sleeping = 0;
        u32 notResting = 0;
        u32 drifted = 0;
        std::string firstProblem = {};
        for (const authored_box &box : boxes) {
            const physics::rigid_body *body = world.get<physics::rigid_body>(box.entity);
            const scene::world_transform *placed = world.get<scene::world_transform>(box.entity);
            if (body == nullptr || placed == nullptr) {
                ++missing;
                continue;
            }
            const math::vec3 position(placed->matrix[3]);
            const bool rests = position.y >= REST_HEIGHT_MIN && position.y <= REST_HEIGHT_MAX;
            const bool straight = std::abs(position.x - box.position.x) < DRIFT_LIMIT
              && std::abs(position.z - box.position.z) < DRIFT_LIMIT;
            if (body->isSleeping) {
                ++sleeping;
            }
            if (!rests) {
                ++notResting;
            }
            if (!straight) {
                ++drifted;
            }
            if (firstProblem.empty() && (body->isSleeping || !rests || !straight)) {
                firstProblem = std::format(
                  "the box authored at {} is at {}, sleeping {}",
                  describe(box.position),
                  describe(position),
                  body->isSleeping
                );
            }
        }
        INFO(firstProblem);
        CHECK(missing == 0);
        CHECK(sleeping == 0);
        CHECK(notResting == 0);
        CHECK(drifted == 0);
    }
}

TEST_SUITE("integration/stress_sample") {

    TEST_CASE(
      "stress_sample - the command file builds 10,000 dynamic boxes that boot headless and settle in 120 frames [slow]"
    ) {
        const temp_directory scratch("integration_stress_sample");
        const std::filesystem::path project = stage_project(scratch.file("project"));
        const assets::asset_id meshId = cube_mesh_id();

        replay(project, scratch.file("user_config"));
        REQUIRE(std::filesystem::is_regular_file(project / STRESS_SAMPLE_SCENE_FILE));

        // The project's startup scene is the one the replay saved. checkMemory stays on: the fixture's memory guard
        // holds the whole engine run, so everything allocated below is released before the fixture is destroyed.
        headless_engine_options options = integration_test::renderer_options();
        options.enablePhysics = true;
        options.projectDirectory = &project;
        headless_engine engine(options);
        REQUIRE(engine.renderer_enabled());
        REQUIRE(engine.context().physics != nullptr);
        REQUIRE_FALSE(engine.context().physics->settings().allowSleeping);
        CHECK(engine.active_scene().name() == "stress_test");

        const std::vector<authored_box> boxes = check_structure(engine.world(), meshId);

        const assets::asset_manager &manager = *engine.context().assets;
        u32 loadFrames = 0;
        while (manager.state_of(meshId) != assets::asset_state::LOADED && loadFrames < MESH_LOAD_FRAME_LIMIT) {
            engine.step_frames(1);
            ++loadFrames;
        }
        REQUIRE_MESSAGE(
          manager.state_of(meshId) == assets::asset_state::LOADED,
          "the cube mesh is ", assets::to_string(manager.state_of(meshId)), " after ", loadFrames, " frame(s)"
        );

        engine.step_frames(SETTLE_FRAMES);
        CHECK(engine.frame_index() == loadFrames + SETTLE_FRAMES);
        CHECK_FALSE(engine.application().is_quit_requested());
        const physics::physics_world &physicsWorld = *engine.context().physics;
        CHECK(physicsWorld.body_count() == BOX_COUNT + 1);
        CHECK(physicsWorld.active_body_count() == BOX_COUNT);
        check_settled(engine.world(), boxes);
        CHECK(engine.logs().count(core::log_level::ERR) == 0);
    }
}
