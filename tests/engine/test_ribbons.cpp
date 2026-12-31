#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/approx.h"
#include "engine_test_support.h"

#include "engine/subsystems/renderer_components.h"
#include "engine/subsystems/renderer_subsystem.h"

#include "conjure/core/error.h"
#include "conjure/core/math.h"
#include "conjure/core/string_id.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/ecs_error.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/world.h"
#include "conjure/ecs/world_hash.h"
#include "conjure/engine/application.h"
#include "conjure/engine/application_desc.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/engine_time.h"
#include "conjure/renderer/components.h"
#include "conjure/renderer/render_scene.h"
#include "conjure/scene/components.h"
#include "conjure/scene/prefab.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_manager.h"
#include "conjure/scene/scene_serializer.h"
#include "conjure/scene/transform_system.h"

#include <algorithm>
#include <array>
#include <initializer_list>
#include <limits>
#include <string>

using namespace conjure;
using namespace conjure::engine;
using namespace conjure::testing;

namespace {
    [[nodiscard]] engine_config ribbon_config() {
        auto config = engine_test::inline_config();
        engine_test::enable_null_rendering(config);
        // Supply the two physics poses explicitly, including discontinuities between steps.
        config.physics.enabled = false;
        return config;
    }

    struct ribbon_fixture {
        application app;
        renderer::render_scene picture = {};
        ecs::entity parent = {};
        ecs::entity owner = {};

        ribbon_fixture() : app(engine_test::make_desc(ribbon_config())) {
            REQUIRE_FALSE(engine_test::shader_directory().empty());
            CONJURE_REQUIRE_OK(app.initialise());
            app.set_simulation_mode(simulation_mode::PAUSED);
            const auto root = level().create_entity(core::string_id("Parent"));
            CONJURE_REQUIRE_OK(root);
            parent = root.value();
            const auto child = level().create_entity(core::string_id("Stroke"), parent);
            CONJURE_REQUIRE_OK(child);
            owner = child.value();
        }

        scene::scene &level() {
            return app.context().scenes->active();
        }

        ecs::world &world() {
            return *app.context().world;
        }

        renderer_subsystem &subsystem() {
            return CONJURE_REQUIRE_NOT_NULL(renderer_subsystem::find(app.subsystems()));
        }

        void draw() {
            render_extract_runner extraction(app.context(), subsystem());
            extraction.run(picture);
        }

        void move(f32 x) {
            scene::local_transform pose = {};
            pose.position.x = x;
            CONJURE_REQUIRE_OK(level().set_local_transform(owner, pose));
        }

        void tick(f32 x) {
            move(x);
            app.step_fixed(1);
            CONJURE_REQUIRE_OK(app.step_frame());
            draw();
        }
    };

    [[nodiscard]] renderer::line_component saved_path() {
        renderer::line_component line = {};
        REQUIRE(line.points.size() == 64);
        line.pointCount = 64;
        for (u32 i = 0; i < line.pointCount; ++i) {
            line.points[i] = math::vec3(0, static_cast<f32>(i), 1);
        }
        return line;
    }
}

TEST_SUITE("engine/ribbons") {

    TEST_CASE("line - 1024 copied script points override all 64 saved local points until reset") {
        ribbon_fixture rig = {};
        const auto saved = saved_path();
        CONJURE_REQUIRE_OK(rig.world().add<renderer::line_component>(rig.owner, saved));
        rig.tick(7.0f);
        const auto &points = rig.picture.ribbonPoints;
        REQUIRE(points.size() == 64);
        const auto before = ecs::world_hash(rig.world());
        std::array<math::vec3, 1024> live = {};
        for (usize i = 0; i < live.size(); ++i) {
            live[i] = math::vec3(static_cast<f32>(i), 2, 3);
        }
        CONJURE_REQUIRE_OK(rig.app.set_line_points(rig.owner, live));
        live.back() = math::vec3(9999.0f);
        rig.draw();
        REQUIRE(points.size() == 1024);
        CHECK(points.front().position == math::vec3(7, 2, 3));
        CHECK(points.back().position == math::vec3(1030, 2, 3));
        CHECK(ecs::world_hash(rig.world()) == before);
        CHECK(CONJURE_REQUIRE_NOT_NULL(rig.world().get<renderer::line_component>(rig.owner)) == saved);
        CONJURE_REQUIRE_OK(rig.app.set_line_points(rig.owner, {}));
        rig.draw();
        REQUIRE(points.size() == 64);
        for (usize i = 0; i < points.size(); ++i) {
            CHECK(points[i].position == saved.points[i] + math::vec3(7, 0, 0));
        }
    }

    TEST_CASE("line - oversized and nonfinite requests leave the current override intact") {
        ribbon_fixture rig = {};
        CONJURE_REQUIRE_OK(rig.world().add<renderer::line_component>(rig.owner, {}));
        const std::array path = {math::vec3(0, 1, 0), math::vec3(0, 2, 0)};
        CONJURE_REQUIRE_OK(rig.app.set_line_points(rig.owner, path));
        rig.tick(0.0f);
        const auto original = rig.picture.ribbonPoints;
        REQUIRE(original.size() == 2);
        const std::array<math::vec3, 1025> tooMany = {};
        const auto rejected = rig.app.set_line_points(rig.owner, tooMany);
        REQUIRE_FALSE(rejected.has_value());
        CHECK(rejected.get_error().is(core::error_code::INVALID_ARGUMENT));
        CHECK(rejected.get_error().message().find("1025") != std::string::npos);
        CHECK(rejected.get_error().message().find("1024") != std::string::npos);
        rig.draw();
        CHECK(rig.picture.ribbonPoints == original);
        constexpr f32 INF = std::numeric_limits<f32>::infinity();
        for (const f32 bad : {INF, -INF, std::numeric_limits<f32>::quiet_NaN()}) {
            for (int axis = 0; axis < 3; ++axis) {
                auto broken = path;
                broken.back()[axis] = bad;
                CONJURE_CHECK_ERROR(rig.app.set_line_points(rig.owner, broken), core::error_code::INVALID_ARGUMENT);
                rig.draw();
                CHECK(rig.picture.ribbonPoints == original);
            }
        }
    }

    TEST_CASE("line - a closed line with two corners stays visible as an open one") {
        for (const u32 count : {2u, 3u}) {
            CAPTURE(count);
            ribbon_fixture rig = {};
            renderer::line_component line = {};
            line.pointCount = count;                // the third corner is the first one again
            line.closed = true;
            line.roundEnd = true;
            CONJURE_REQUIRE_OK(rig.world().add<renderer::line_component>(rig.owner, line));
            rig.tick(0.0f);
            REQUIRE(rig.picture.ribbons.size() == 1);
            const auto &strip = rig.picture.ribbons.front();
            CHECK_FALSE(strip.closed);
            CHECK(strip.roundEnd);
            REQUIRE(strip.count == 2);
            REQUIRE(rig.picture.ribbonPoints.size() == 2);
            CHECK(rig.picture.ribbonPoints[0] == renderer::ribbon_point{math::vec3(0.0f), 0.0f});
            CHECK(rig.picture.ribbonPoints[1] == renderer::ribbon_point{math::vec3(1.0f, 0.0f, 0.0f), 1.0f});
        }
    }

    TEST_CASE("line - closed shape drops duplicate corners and uses distance for its ramp") {
        ribbon_fixture rig = {};
        auto line = saved_path();
        line.pointCount = 5;
        line.points[2] = line.points[1];
        line.points[3] = math::vec3(3, 1, 1);
        line.points[4] = line.points[0];
        line.closed = true;
        line.flat = true;
        line.startWidth = 2.0f;
        line.endWidth = 0.125f;
        line.startColour = math::vec4(1, 0, 0, 1);
        line.endColour = math::vec4(0, 0, 1, 0);
        line.layer = -3;
        line.order = 8;
        CONJURE_REQUIRE_OK(rig.world().add<renderer::line_component>(rig.owner, line));
        rig.tick(0.0f);
        REQUIRE(rig.picture.ribbons.size() == 1);
        const auto &strip = rig.picture.ribbons.front();
        CHECK(strip.closed);
        CHECK(strip.flat);
        CHECK(strip.layer == -3);
        CHECK(strip.order == 8);
        CHECK(strip.startWidth == line.startWidth);
        CHECK(strip.endWidth == line.endWidth);
        CHECK(strip.startColour == line.startColour);
        CHECK(strip.endColour == line.endColour);
        REQUIRE(rig.picture.ribbonPoints.size() == 3);
        CHECK(rig.picture.ribbonPoints[1].progress == 0.25f);
        CHECK(rig.picture.ribbonPoints[2].progress == 1.0f);
        auto &live = CONJURE_REQUIRE_NOT_NULL(rig.world().get<renderer::line_component>(rig.owner));
        live.pointCount = 3;                        // two different corners are left
        rig.draw();
        REQUIRE(rig.picture.ribbons.size() == 1);
        CHECK_FALSE(rig.picture.ribbons.front().closed);
        live.points[1] = live.points[0];
        live.points[2] = live.points[0];
        rig.draw();
        CHECK(rig.picture.ribbons.empty());
        CHECK(rig.picture.ribbonPoints.empty());
    }

    TEST_CASE("line - switching the component off discards the override and rejects writes") {
        ribbon_fixture rig = {};
        auto &world = rig.world();
        CONJURE_REQUIRE_OK(world.add<renderer::line_component>(rig.owner, saved_path()));
        const std::array path = {math::vec3(0), math::vec3(4)};
        CONJURE_REQUIRE_OK(rig.app.set_line_points(rig.owner, path));
        const auto id = world.registry().id_of<renderer::line_component>();
        CONJURE_REQUIRE_OK(world.set_component_enabled(rig.owner, id, false));
        rig.draw();
        CHECK(rig.picture.ribbons.empty());
        CONJURE_CHECK_ERROR(rig.app.set_line_points(rig.owner, path), ecs::ecs_error::COMPONENT_NOT_PRESENT);
        CONJURE_REQUIRE_OK(world.set_component_enabled(rig.owner, id, true));
        rig.draw();
        CHECK(rig.picture.ribbonPoints.size() == 64);
    }

    TEST_CASE("trail - only whole distance samples persist behind the live tip and expire in game time") {
        ribbon_fixture rig = {};
        renderer::trail_component trail = {};
        trail.minDistance = 0.5f;
        trail.startWidth = 0.2f;
        trail.endWidth = 0.1f;
        trail.startColour = math::vec4(0, 1, 1, 1);
        trail.endColour = math::vec4(1, 0, 1, 0);
        trail.roundStart = true;
        trail.flat = true;
        trail.lifetime = 4.5f * rig.app.context().time->fixedDeltaTime;
        CONJURE_REQUIRE_OK(rig.world().add<renderer::trail_component>(rig.owner, trail));
        rig.tick(0.0f);
        rig.tick(0.25f);
        const auto &points = rig.picture.ribbonPoints;
        REQUIRE(points.size() == 2);
        CHECK(points.front().position.x == 0.25f);
        CHECK(points.front().progress == 0.0f);
        rig.tick(0.5f);
        REQUIRE(points.size() == 2);
        CHECK(points.back().position.x == 0.0f);
        CONJURE_CHECK_APPROX(points.back().progress, 2.0f / 4.5f);
        REQUIRE(rig.picture.ribbons.size() == 1);
        const auto &strip = rig.picture.ribbons.front();
        CHECK(strip.roundStart);
        CHECK_FALSE(strip.roundEnd);
        CHECK(strip.flat);
        CHECK(strip.startWidth == trail.startWidth);
        CHECK(strip.endWidth == trail.endWidth);
        CHECK(strip.startColour == trail.startColour);
        CHECK(strip.endColour == trail.endColour);
        const auto paused = points;
        CONJURE_REQUIRE_OK(rig.app.step_frame(0.25));
        rig.draw();
        CHECK(points == paused);
        rig.tick(0.75f);
        REQUIRE(points.size() == 3);
        CHECK(points[1].position.x == 0.5f);
        auto &live = CONJURE_REQUIRE_NOT_NULL(rig.world().get<renderer::trail_component>(rig.owner));
        live.emitting = false;
        rig.tick(8.0f);
        REQUIRE(points.size() == 2);
        CHECK(points.front().position.x == 0.5f);
        CONJURE_CHECK_APPROX(points.front().progress, 2.0f / 4.5f);
        rig.tick(9.0f);
        CHECK(points.empty());
        CHECK(rig.picture.ribbons.empty());
    }

    TEST_CASE("trail - resuming emission across a gap leaves two independent fading strokes") {
        ribbon_fixture rig = {};
        CONJURE_REQUIRE_OK(rig.world().add<renderer::trail_component>(rig.owner));
        rig.tick(0.0f);
        rig.tick(1.0f);
        CONJURE_REQUIRE_NOT_NULL(rig.world().get<renderer::trail_component>(rig.owner)).emitting = false;
        rig.tick(8.0f);
        CONJURE_REQUIRE_NOT_NULL(rig.world().get<renderer::trail_component>(rig.owner)).emitting = true;
        rig.tick(10.0f);
        rig.tick(11.0f);
        REQUIRE(rig.picture.ribbons.size() == 2);
        const auto &points = rig.picture.ribbonPoints;
        REQUIRE(points.size() == 4);
        CHECK(rig.picture.ribbons[0].count == 2);
        CHECK(rig.picture.ribbons[1].first == 2);
        CHECK(points[0].position.x == 11.0f);
        CHECK(points[1].position.x == 10.0f);
        CHECK(points[2].position.x == 1.0f);
        CHECK(points[3].position.x == 0.0f);
        CHECK(points[2].progress > points[1].progress);
    }

    TEST_CASE("trail - switching emission between fixed steps never joins the old stroke to the moving tip") {
        ribbon_fixture rig = {};
        CONJURE_REQUIRE_OK(rig.world().add<renderer::trail_component>(rig.owner));
        rig.tick(0.0f);
        rig.tick(1.0f);
        const auto &points = rig.picture.ribbonPoints;
        REQUIRE(points.size() == 2);
        const f32 progress = points.back().progress;
        const auto step = rig.app.context().time->fixedStepIndex;
        const auto repaint = [&](bool emitting, f32 x) {
            CONJURE_REQUIRE_NOT_NULL(rig.world().get<renderer::trail_component>(rig.owner)).emitting = emitting;
            rig.move(x);
            CONJURE_REQUIRE_OK(rig.app.step_frame());
            rig.draw();
            CHECK(rig.app.context().time->fixedStepIndex == step);
            REQUIRE(points.size() == 2);
            CHECK(points.front().position.x == 1.0f);
            CHECK(points.back().progress == progress);
        };
        repaint(false, 1.5f);
        repaint(true, 2.0f);
        rig.tick(2.0f);
        REQUIRE(points.size() == 2);
        rig.tick(3.0f);
        REQUIRE(rig.picture.ribbons.size() == 2);
        REQUIRE(points.size() == 4);
        CHECK(points[0].position.x == 3.0f);
        CHECK(points[1].position.x == 2.0f);
        CHECK(points[2].position.x == 1.0f);
        CHECK(points[3].position.x == 0.0f);
        CHECK(points.back().progress > progress);
    }

    TEST_CASE("trail - an ordinary large move draws through while Clear and switches break history") {
        ribbon_fixture rig = {};
        auto &world = rig.world();
        CONJURE_REQUIRE_OK(world.add<renderer::trail_component>(rig.owner));
        rig.tick(0.0f);
        rig.tick(10000.0f);
        const auto &points = rig.picture.ribbonPoints;
        REQUIRE(points.size() == 2);
        CHECK(points[0].position.x == 10000.0f);
        CHECK(points[1].position.x == 0.0f);
        SUBCASE("clear before moving again") {
            CONJURE_REQUIRE_OK(rig.app.clear_trail(rig.owner));
            rig.draw();
            CHECK(points.empty());
        }
        SUBCASE("component") {
            const auto id = world.registry().id_of<renderer::trail_component>();
            CONJURE_REQUIRE_OK(world.set_component_enabled(rig.owner, id, false));
            CONJURE_REQUIRE_OK(world.set_component_enabled(rig.owner, id, true));
        }
        SUBCASE("owner") {
            CONJURE_REQUIRE_OK(rig.level().set_enabled(rig.owner, false));
            CONJURE_REQUIRE_OK(rig.level().set_enabled(rig.owner, true));
        }
        SUBCASE("ancestor") {
            CONJURE_REQUIRE_OK(rig.level().set_enabled(rig.parent, false));
            rig.tick(20.0f);
            CHECK(points.empty());
            CONJURE_REQUIRE_OK(rig.level().set_enabled(rig.parent, true));
        }
        rig.tick(30.0f);
        CHECK(points.empty());
        rig.tick(31.0f);
        REQUIRE(points.size() == 2);
        CHECK(points[1].position.x == 30.0f);
    }

    TEST_CASE("trail - an offset child follows the interpolated body and never joins across a teleport") {
        ribbon_fixture rig = {};
        auto &world = rig.world();
        rig.move(1.0f);
        CONJURE_REQUIRE_OK(world.add<renderer::trail_component>(rig.owner));
        CONJURE_REQUIRE_OK(world.add<scene::interpolated_transform>(rig.parent));
        rig.app.step_fixed(0);
        CONJURE_REQUIRE_OK(rig.app.step_frame());
        rig.app.set_simulation_mode(simulation_mode::RUNNING);
        rig.app.context().scenes->transforms().set_interpolation_enabled(true);
        const f64 step = static_cast<f64>(rig.app.context().time->fixedDeltaTime);
        CONJURE_REQUIRE_OK(rig.app.step_frame(1.5 * step));
        auto &pose = CONJURE_REQUIRE_NOT_NULL(world.get<scene::interpolated_transform>(rig.parent));
        pose.previous.rotation = -pose.current.rotation;
        pose.current.position.x = 4.0f;
        CONJURE_REQUIRE_OK(rig.app.step_frame(step));
        rig.draw();
        const auto &points = rig.picture.ribbonPoints;
        REQUIRE(points.size() == 2);
        CONJURE_CHECK_APPROX(points[0].position, math::vec3(3, 0, 0));
        CONJURE_CHECK_APPROX(points[1].position, math::vec3(1, 0, 0));
        CONJURE_CHECK_APPROX(points[1].progress, 0.5f * static_cast<f32>(step));
        auto &next = CONJURE_REQUIRE_NOT_NULL(world.get<scene::interpolated_transform>(rig.parent));
        SUBCASE("position reset") {
            next.current.position.x = 1000.0f;
        }
        SUBCASE("rotation reset alone") {
            next.current.rotation = math::quat(0, 0, 0, 1);
        }
        next.previous = next.current;
        CONJURE_REQUIRE_OK(rig.app.step_frame(step));
        rig.draw();
        CHECK(points.empty());
    }

    TEST_CASE("ribbons - duplicates and prefab copies inherit settings without script points or trail history") {
        ribbon_fixture rig = {};
        const auto line = saved_path();
        renderer::trail_component trail = {};
        trail.startWidth = 0.25f;
        auto &world = rig.world();
        CONJURE_REQUIRE_OK(world.add<renderer::line_component>(rig.owner, line));
        CONJURE_REQUIRE_OK(world.add<renderer::trail_component>(rig.owner, trail));
        const std::array live = {math::vec3(0), math::vec3(2), math::vec3(4)};
        CONJURE_REQUIRE_OK(rig.app.set_line_points(rig.owner, live));
        rig.tick(0.0f);
        rig.tick(1.0f);
        REQUIRE(rig.picture.ribbons.size() == 2);
        ecs::entity copy = {};
        SUBCASE("duplicate") {
            const auto twin = rig.level().duplicate_subtree(rig.owner);
            CONJURE_REQUIRE_OK(twin);
            copy = twin.value();
        }
        SUBCASE("prefab") {
            const auto doc = scene::prefab::build_document(rig.level(), rig.owner, "Stroke");
            CONJURE_REQUIRE_OK(doc);
            scene::prefab_asset asset = {};
            asset.archive = doc.value().archive;
            asset.name = doc.value().name;
            asset.id = core::uuid::generate();
            const auto instance = scene::prefab::instantiate(rig.level(), asset);
            CONJURE_REQUIRE_OK(instance);
            copy = instance.value();
        }
        SUBCASE("old slot reused after destruction") {
            const auto stale = rig.owner;
            CONJURE_REQUIRE_OK(rig.level().destroy_now(stale));
            const auto fresh = rig.level().create_entity(core::string_id("New"));
            CONJURE_REQUIRE_OK(fresh);
            copy = fresh.value();
            REQUIRE(copy.index == stale.index);
            CHECK(copy.generation != stale.generation);
            CONJURE_REQUIRE_OK(world.add<renderer::line_component>(copy, line));
            CONJURE_REQUIRE_OK(world.add<renderer::trail_component>(copy, trail));
            CONJURE_CHECK_ERROR(rig.app.set_line_points(stale, live), ecs::ecs_error::ENTITY_NOT_ALIVE);
            CONJURE_CHECK_ERROR(rig.app.clear_trail(stale), ecs::ecs_error::ENTITY_NOT_ALIVE);
        }
        CHECK(CONJURE_REQUIRE_NOT_NULL(world.get<renderer::line_component>(copy)) == line);
        CHECK(CONJURE_REQUIRE_NOT_NULL(world.get<renderer::trail_component>(copy)) == trail);
        rig.draw();
        const auto &strips = rig.picture.ribbons;
        CHECK(strips.size() == (world.is_alive(rig.owner) ? 3u : 1u));
        CHECK(std::ranges::count(strips, 64u, &renderer::ribbon::count) == 1);
        CHECK(std::ranges::count(strips, 3u, &renderer::ribbon::count) == (world.is_alive(rig.owner) ? 1 : 0));
    }

    TEST_CASE("ribbons - warm updates and extraction wrap the history without allocating") {
        ribbon_fixture rig = {};
        renderer::trail_component trail = {};
        trail.lifetime = 20.0f;
        CONJURE_REQUIRE_OK(rig.world().add<renderer::trail_component>(rig.owner, trail));
        CONJURE_REQUIRE_OK(rig.world().add<renderer::line_component>(rig.owner, saved_path()));
        render_extract_runner extraction(rig.app.context(), rig.subsystem());
        std::array<math::vec3, 1024> live = {};
        for (usize i = 0; i < live.size(); ++i) {
            live[i].x = static_cast<f32>(i);
        }
        for (u32 i = 0; i < 260; ++i) {
            rig.move(static_cast<f32>(i));
            rig.app.step_fixed(1);
            CONJURE_REQUIRE_OK(rig.app.step_frame());
            live.front().y = static_cast<f32>(i);
            allocation_scope scope = {};
            const auto result = rig.app.set_line_points(rig.owner, live);
            extraction.run(rig.picture);
            const u64 allocations = scope.allocation_count();
            CONJURE_REQUIRE_OK(result);
            if (i >= 257) {
                CHECK(allocations == 0);
            }
        }
        REQUIRE(rig.picture.ribbons.size() == 2);
        REQUIRE(rig.picture.ribbonPoints.size() == 1024 + 256);
        const auto &points = rig.picture.ribbonPoints;
        CHECK(points[0].position.y == 259.0f);
        CHECK(points[1024].position.x == 259.0f);
        CHECK(points.back().position.x == 4.0f);
    }
}
