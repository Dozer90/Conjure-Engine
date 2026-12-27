#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "conjure/testing/allocation_scope.h"

#include "conjure/core/json/document.h"
#include "conjure/core/math.h"
#include "conjure/core/string_id.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/world.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/picker.h"
#include "conjure/editor/selection_set.h"
#include "conjure/scene/scene.h"
#include "editor/core/overlay_shapes.h"

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    #include "conjure/assets/asset_manager.h"
    #include "conjure/assets/asset_ref.h"
    #include "conjure/assets/asset_slot.h"
    #include "conjure/physics/collision_mesh_asset.h"
    #include "conjure/physics/components.h"
    #include "conjure/physics/physics_world.h"
#endif

#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// editor/core/overlay_shapes.h (docs/design/04b_editor_widget_kit.md 3.16.12; code sweep F519): the Scene view's
// Bounds and Physics overlays as world-space lines. The shapes' edges and circles where they lie, a sink that refuses
// a line ending the walk, each active entity's pick bounds (a selected one's apart, a disabled one's none) and each
// collider at its entity's transform and its own offset and rotation, a trigger's apart, nothing allocated on the way;
// a convex collider's hull, the physics world's, built once (the hull cache: its key, its frame budget, its evictions).
// How the Scene view paints them, and that no game view shows them: tests/editor/ui/panels/test_viewport_panel.cpp.

using namespace conjure;
using namespace conjure::editor;

namespace {
    constexpr f32 TOLERANCE = 1.0e-4f;

    struct recorded_line {
        math::vec3 from = math::vec3(0.0f);
        math::vec3 to = math::vec3(0.0f);
        overlay_mark mark = overlay_mark::BOUNDS;
    };

    /// <summary>
    /// Keeps every line it is handed, refusing those past its limit; its view sees every box, or those that meet the
    /// box set_view gives it (and counts the boxes it was asked about).
    /// </summary>
    class recording_sink final : public overlay_line_sink {
        private:
            std::vector<recorded_line> mLines = {};
            usize mLimit = std::numeric_limits<usize>::max();
            std::optional<math::aabb> mView = std::nullopt;
            mutable usize mAsked = 0;

        public:
            recording_sink() = default;

            explicit recording_sink(usize limit) :
                mLimit(limit) {}

            ~recording_sink() override = default;

        public:
            [[nodiscard]] bool line(const math::vec3 &from, const math::vec3 &to, overlay_mark mark) override {
                if (mLines.size() >= mLimit) {
                    return false;
                }
                mLines.push_back(recorded_line{from, to, mark});
                return true;
            }

            [[nodiscard]] bool sees(const math::aabb &bounds) const override {
                ++mAsked;
                return !mView.has_value() || mView->intersects(bounds);
            }

            void set_view(const math::aabb &view) {
                mView = view;
            }

            [[nodiscard]] usize asked() const noexcept {
                return mAsked;
            }

            [[nodiscard]] const std::vector<recorded_line> &lines() const noexcept {
                return mLines;
            }

            /// <summary>
            /// The lines of one mark.
            /// </summary>
            [[nodiscard]] usize count(overlay_mark mark) const noexcept {
                usize found = 0;
                for (const recorded_line &line : mLines) {
                    found += line.mark == mark ? 1 : 0;
                }
                return found;
            }

            /// <summary>
            /// The box around every end of every line of one mark (invalid when there is none).
            /// </summary>
            [[nodiscard]] math::aabb extent(overlay_mark mark) const noexcept {
                math::aabb box = {};
                for (const recorded_line &line : mLines) {
                    if (line.mark == mark) {
                        box.expand(line.from);
                        box.expand(line.to);
                    }
                }
                return box;
            }
    };

    /// <summary>
    /// A sink that takes every line and keeps none: what the allocation gates hand the walks.
    /// </summary>
    class counting_sink final : public overlay_line_sink {
        private:
            usize mLines = 0;

        public:
            counting_sink() = default;
            ~counting_sink() override = default;

        public:
            [[nodiscard]] bool line(const math::vec3 &from, const math::vec3 &to, overlay_mark mark) override {
                (void) from;
                (void) to;
                (void) mark;
                ++mLines;
                return true;
            }

            [[nodiscard]] bool sees(const math::aabb &bounds) const override {
                (void) bounds;
                return true;
            }

            [[nodiscard]] usize lines() const noexcept {
                return mLines;
            }
    };

    [[nodiscard]] bool near(const math::vec3 &actual, const math::vec3 &expected) noexcept {
        return glm::length(actual - expected) <= TOLERANCE * std::max(1.0f, glm::length(expected));
    }

    [[nodiscard]] bool near(const math::aabb &actual, const math::aabb &expected) noexcept {
        return actual.is_valid() && near(actual.min, expected.min) && near(actual.max, expected.max);
    }

    /// <summary>
    /// A sprite 'size' across on a new entity at 'position'; its guid.
    /// </summary>
    [[nodiscard]] std::string add_sprite(
      editor_test::headless_editor &editor,
      std::string_view name,
      const math::vec3 &position,
      const math::vec2 &size
    ) {
        const std::string guid = editor.create_entity(name);
        (void) editor.ok(
          "component.add",
          core::json::object({
            {"entity", guid},
            {"type", "sprite"},
            {"value", core::json::object({{"size", core::json::array({size.x, size.y})}})},
          })
        );
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({{"entity", guid}, {"position", core::json::array({position.x, position.y, position.z})}})
        );
        return guid;
    }

    [[nodiscard]] std::vector<core::uuid> guids_of(std::string_view guid) {
        const std::optional<core::uuid> parsed = core::uuid::parse(guid);
        REQUIRE(parsed.has_value());
        return {*parsed};
    }

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS

    /// <summary>
    /// Writes a Wavefront file under the project's assets/models and imports it as a collision mesh; its uuid.
    /// </summary>
    [[nodiscard]] std::string import_collision_mesh(
      editor_test::headless_editor &editor,
      std::string_view name,
      std::string_view text
    ) {
        const std::filesystem::path models = editor.project_directory() / "assets" / "models";
        std::filesystem::create_directories(models);
        {
            std::ofstream file(models / std::string(name));
            file << text;
        }
        const core::json::document imported = editor.ok(
          "asset.import",
          core::json::object({{"source", "models/" + std::string(name)}})
        );
        REQUIRE(imported.root()["type"].as_string() == "conjure.physics.collision_mesh");
        return std::string(imported.root()["uuid"].as_string());
    }

    /// <summary>
    /// Requires that the load of a mesh the scene names was asked for and that no frame has run since, so the mesh
    /// cannot be there: a load goes on in the asset manager's update alone, once a frame, and the first one takes it
    /// out of the queue. That same update publishes a mesh the jobs decode quickly enough, so a walk that must find no
    /// mesh comes before the next frame.
    /// </summary>
    void require_load_queued(editor_test::headless_editor &editor, std::string_view mesh) {
        const std::optional<core::uuid> id = core::uuid::parse(mesh);
        REQUIRE(id.has_value());
        const assets::asset_manager &manager = CONJURE_REQUIRE_NOT_NULL(editor.context().assets());
        REQUIRE(manager.state_of(*id) == assets::asset_state::QUEUED);
    }

    /// <summary>
    /// Saves the scene and opens it again, then pumps frames, walking the colliders after each, until a walk draws
    /// 'wanted' colliders. A collision mesh is loaded on the jobs with the scene that names it (scene_manager's batch),
    /// which a loaded machine may take many frames over, so the wait is paced and bounded by time, never by a frame
    /// count (code sweep FT2). The last walk's lines.
    /// </summary>
    [[nodiscard]] std::vector<recorded_line> reopen_until_drawn(
      editor_test::headless_editor &editor,
      convex_hull_cache &hulls,
      u32 wanted
    ) {
        (void) editor.ok("scene.save");
        (void) editor.ok("scene.open", core::json::object({{"path", std::string(editor_test::TEST_SCENE)}}));
        std::vector<recorded_line> lines = {};
        u32 shapes = 0;
        const auto walk = [&editor, &hulls, &lines, &shapes]() {
            editor.pump(1);
            hulls.begin_frame();
            recording_sink sink = {};
            shapes = emit_colliders(editor.scene(), hulls, sink).shapes;
            lines = sink.lines();
        };
        const bool drawnInTime = editor_test::step_until(walk, [&shapes, wanted]() { return shapes >= wanted; });
        CAPTURE(drawnInTime);
        CAPTURE(lines.size());
        CAPTURE(hulls.builds());
        CAPTURE(hulls.size());
        REQUIRE(shapes == wanted);
        return lines;
    }

    // A unit cube about the origin whose +y side is pushed in to its centre: a mesh that is not convex, whose hull is
    // the cube (8 corners, 12 edges) while its own triangles' edges run in to the dent.
    constexpr std::string_view DENTED_CUBE_OBJ =
      "v -0.5 -0.5 -0.5\nv 0.5 -0.5 -0.5\nv 0.5 -0.5 0.5\nv -0.5 -0.5 0.5\n"
      "v -0.5 0.5 -0.5\nv 0.5 0.5 -0.5\nv 0.5 0.5 0.5\nv -0.5 0.5 0.5\nv 0 0 0\n"
      "f 1 2 3\nf 1 3 4\nf 1 5 6\nf 1 6 2\nf 2 6 7\nf 2 7 3\nf 3 7 8\nf 3 8 4\nf 4 8 5\nf 4 5 1\n"
      "f 5 9 6\nf 6 9 7\nf 7 9 8\nf 8 9 5\n";

    /// <summary>
    /// A collision mesh published in a slot of its own, as the asset manager publishes a loaded one: what a
    /// component's asset_ref reads, its version moved on by republish().
    /// </summary>
    class published_mesh {
        private:
            physics::collision_mesh_asset mMesh = {};
            assets::asset_slot mSlot = {};

        public:
            published_mesh(physics::collision_mesh_asset mesh, u64 id) :
                mMesh(std::move(mesh)) {
                mSlot.id = core::uuid(0x4d455348u, id);
                mSlot.object.store(&mMesh);
                mSlot.version.store(1);
                mSlot.state.store(assets::asset_state::LOADED);
            }

            ~published_mesh() = default;

            published_mesh(const published_mesh &) = delete;
            published_mesh &operator=(const published_mesh &) = delete;
            published_mesh(published_mesh &&) = delete;
            published_mesh &operator=(published_mesh &&) = delete;

        public:
            void republish() {
                mSlot.version.fetch_add(1);
            }

            [[nodiscard]] assets::asset_ref<physics::collision_mesh_asset> ref() const {
                return assets::asset_ref<physics::collision_mesh_asset>(mSlot.id, &mSlot);
            }
    };

    /// <summary>
    /// A cube of half extent 'half' about 'centre' (its eight corners, twelve triangles).
    /// </summary>
    [[nodiscard]] physics::collision_mesh_asset box_mesh(const math::vec3 &centre, f32 half) {
        std::vector<math::vec3> positions = {};
        for (u32 corner = 0; corner < 8; ++corner) {
            positions.push_back(centre + math::vec3(
              (corner & 1u) != 0 ? half : -half,
              (corner & 2u) != 0 ? half : -half,
              (corner & 4u) != 0 ? half : -half
            ));
        }
        const std::array<u32, 36> indices = {
            0, 2, 1, 1, 2, 3,  4, 5, 6, 5, 7, 6,  0, 1, 5, 0, 5, 4,
            2, 6, 7, 2, 7, 3,  0, 4, 6, 0, 6, 2,  1, 3, 7, 1, 7, 5,
        };
        core::result<physics::collision_mesh_asset> mesh =
          physics::collision_mesh_asset::from_geometry(positions, indices);
        REQUIRE(mesh.has_value());
        return std::move(mesh).value();
    }

#endif
}

TEST_SUITE("editor/overlay_shapes") {

    TEST_CASE("emit_box - twelve edges between the eight corners, placed by the matrix") {
        recording_sink sink = {};
        const math::mat4 place = glm::translate(math::mat4(1.0f), math::vec3(10.0f, 0.0f, 0.0f)) *
          glm::scale(math::mat4(1.0f), math::vec3(2.0f));
        CHECK(emit_box(place, math::vec3(1.0f, 2.0f, 3.0f), overlay_mark::COLLIDER, sink));
        REQUIRE(sink.lines().size() == 12);
        // Each edge runs along one axis, as long as the box is on it (scaled by 2).
        std::array<usize, 3> along = {0, 0, 0};
        for (const recorded_line &line : sink.lines()) {
            CHECK(line.mark == overlay_mark::COLLIDER);
            const math::vec3 edge = glm::abs(line.to - line.from);
            const usize axis = edge.x > TOLERANCE ? 0 : (edge.y > TOLERANCE ? 1 : 2);
            ++along[axis];
            CHECK(edge[static_cast<math::vec3::length_type>(axis)] ==
              doctest::Approx(4.0f * static_cast<f32>(axis + 1)));
        }
        CHECK(along == std::array<usize, 3>{4, 4, 4});
        const math::aabb placed{math::vec3(8.0f, -4.0f, -6.0f), math::vec3(12.0f, 4.0f, 6.0f)};
        CHECK(near(sink.extent(overlay_mark::COLLIDER), placed));
        // A world box is its own placement; one that is not valid draws nothing.
        recording_sink world = {};
        const math::aabb box{math::vec3(-1.0f, 0.0f, 2.0f), math::vec3(1.0f, 3.0f, 2.5f)};
        CHECK(emit_aabb(box, overlay_mark::BOUNDS, world));
        CHECK(world.lines().size() == 12);
        CHECK(near(world.extent(overlay_mark::BOUNDS), box));
        recording_sink none = {};
        CHECK(emit_aabb(math::aabb{}, overlay_mark::BOUNDS, none));
        CHECK(none.lines().empty());
    }

    TEST_CASE("emit_sphere and emit_capsule - circles of the radius, the capsule's ends half its height out") {
        recording_sink sphere = {};
        const math::mat4 place = glm::translate(math::mat4(1.0f), math::vec3(0.0f, 5.0f, 0.0f));
        CHECK(emit_sphere(place, 2.0f, overlay_mark::TRIGGER, sphere));
        CHECK(sphere.lines().size() == 3 * OVERLAY_CIRCLE_SEGMENTS);
        for (const recorded_line &line : sphere.lines()) {
            CHECK(glm::length(line.from - math::vec3(0.0f, 5.0f, 0.0f)) == doctest::Approx(2.0f));
        }
        CHECK(near(
          sphere.extent(overlay_mark::TRIGGER),
          math::aabb{math::vec3(-2.0f, 3.0f, -2.0f), math::vec3(2.0f, 7.0f, 2.0f)}
        ));
        // A capsule of radius 0.5 whose half spheres' centres lie 1 above and below: 3 tall, 1 across.
        recording_sink capsule = {};
        CHECK(emit_capsule(math::mat4(1.0f), 0.5f, 1.0f, overlay_mark::COLLIDER, capsule));
        // Two rings, two outlines of two half circles and two sides.
        CHECK(capsule.lines().size() == 2 * OVERLAY_CIRCLE_SEGMENTS + 2 * (OVERLAY_CIRCLE_SEGMENTS + 2));
        CHECK(near(
          capsule.extent(overlay_mark::COLLIDER),
          math::aabb{math::vec3(-0.5f, -1.5f, -0.5f), math::vec3(0.5f, 1.5f, 0.5f)}
        ));
        for (const recorded_line &line : capsule.lines()) {
            // Every point lies on the capsule's surface: within the radius of its axis segment.
            for (const math::vec3 &point : {line.from, line.to}) {
                const math::vec3 onAxis(0.0f, std::clamp(point.y, -1.0f, 1.0f), 0.0f);
                CHECK(glm::length(point - onAxis) == doctest::Approx(0.5f).epsilon(1.0e-3));
            }
        }
    }

    TEST_CASE("emit_mesh - three edges a triangle, a triangle with an index past the positions skipped") {
        const std::array<math::vec3, 4> positions = {
            math::vec3(0.0f, 0.0f, 0.0f),
            math::vec3(1.0f, 0.0f, 0.0f),
            math::vec3(0.0f, 1.0f, 0.0f),
            math::vec3(0.0f, 0.0f, 1.0f),
        };
        // Two triangles, one with an index past the positions, and two indices that make no triangle.
        const std::array<u32, 11> indices = {0, 1, 2, 0, 2, 3, 0, 1, 9, 1, 2};
        recording_sink sink = {};
        const math::mat4 place = glm::translate(math::mat4(1.0f), math::vec3(0.0f, 0.0f, -4.0f));
        CHECK(emit_mesh(place, positions, indices, overlay_mark::COLLIDER, sink));
        REQUIRE(sink.lines().size() == 6);
        CHECK(near(sink.lines()[0].from, math::vec3(0.0f, 0.0f, -4.0f)));
        CHECK(near(sink.lines()[0].to, math::vec3(1.0f, 0.0f, -4.0f)));
        CHECK(near(sink.lines()[5].from, math::vec3(0.0f, 0.0f, -3.0f)));
        CHECK(near(sink.lines()[5].to, math::vec3(0.0f, 0.0f, -4.0f)));
    }

    TEST_CASE("overlay_shapes - a shape stops at the first line its sink refuses") {
        recording_sink box(5);
        CHECK_FALSE(emit_box(math::mat4(1.0f), math::vec3(1.0f), overlay_mark::BOUNDS, box));
        CHECK(box.lines().size() == 5);
        recording_sink sphere(OVERLAY_CIRCLE_SEGMENTS + 3);
        CHECK_FALSE(emit_sphere(math::mat4(1.0f), 1.0f, overlay_mark::COLLIDER, sphere));
        CHECK(sphere.lines().size() == OVERLAY_CIRCLE_SEGMENTS + 3);
        recording_sink capsule(2 * OVERLAY_CIRCLE_SEGMENTS + 1);
        CHECK_FALSE(emit_capsule(math::mat4(1.0f), 1.0f, 1.0f, overlay_mark::COLLIDER, capsule));
        CHECK(capsule.lines().size() == 2 * OVERLAY_CIRCLE_SEGMENTS + 1);
        const std::array<math::vec3, 3> positions = {
            math::vec3(0.0f),
            math::vec3(1.0f, 0.0f, 0.0f),
            math::vec3(0.0f, 1.0f, 0.0f),
        };
        const std::array<u32, 6> indices = {0, 1, 2, 2, 1, 0};
        recording_sink mesh(4);
        CHECK_FALSE(emit_mesh(math::mat4(1.0f), positions, indices, overlay_mark::COLLIDER, mesh));
        CHECK(mesh.lines().size() == 4);
    }

    TEST_CASE("emit_bounds - each active entity's pick bounds once, a selected one's apart, a disabled one's none") {
        editor_test::headless_editor editor = {};
        const std::string left = add_sprite(editor, "Left", math::vec3(-3.0f, 0.0f, 0.0f), math::vec2(2.0f, 1.0f));
        const std::string right = add_sprite(editor, "Right", math::vec3(3.0f, 1.0f, 0.0f), math::vec2(1.0f, 1.0f));
        const std::string hidden = add_sprite(editor, "Hidden", math::vec3(0.0f, 8.0f, 0.0f), math::vec2(1.0f, 1.0f));
        // An empty and a group have no bounds a click picks by.
        (void) editor.create_entity("Empty");
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", hidden}, {"enabled", false}}));
        editor.context().selection().set(guids_of(right));
        editor.pump(2);

        recording_sink sink = {};
        const overlay_walk walk = emit_bounds(editor.scene(), editor.context().selection(), sink);
        CHECK(walk.complete);
        CHECK(walk.shapes == 2);
        CHECK(walk.visited >= 2);
        CHECK(sink.count(overlay_mark::BOUNDS) == 12);
        CHECK(sink.count(overlay_mark::SELECTED_BOUNDS) == 12);
        // Each its own pick bounds: the sprite's quad about its position.
        const std::optional<core::uuid> leftGuid = core::uuid::parse(left);
        const std::optional<core::uuid> rightGuid = core::uuid::parse(right);
        REQUIRE(leftGuid.has_value());
        REQUIRE(rightGuid.has_value());
        const scene::scene &scene = editor.scene();
        const std::optional<math::aabb> leftBounds = pick_bounds(scene, scene.find_guid(*leftGuid));
        const std::optional<math::aabb> rightBounds = pick_bounds(scene, scene.find_guid(*rightGuid));
        REQUIRE(leftBounds.has_value());
        REQUIRE(rightBounds.has_value());
        CHECK(near(sink.extent(overlay_mark::BOUNDS), *leftBounds));
        CHECK(near(sink.extent(overlay_mark::SELECTED_BOUNDS), *rightBounds));
        CHECK(sink.extent(overlay_mark::BOUNDS).min.x == doctest::Approx(-4.0f));
        // Enabled again, the hidden sprite has its bounds too.
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", hidden}, {"enabled", true}}));
        editor.pump(1);
        recording_sink again = {};
        CHECK(emit_bounds(editor.scene(), editor.context().selection(), again).shapes == 3);
        // A sink that takes nothing more ends the walk.
        recording_sink refusing(14);
        const overlay_walk cut = emit_bounds(editor.scene(), editor.context().selection(), refusing);
        CHECK_FALSE(cut.complete);
        CHECK(cut.shapes == 1);
    }

    TEST_CASE("emit_bounds - looks at MAX_OVERLAY_ENTITIES entities at most and allocates nothing on the way") {
        editor_test::headless_editor editor = {};
        const std::string first = add_sprite(editor, "First", math::vec3(0.0f), math::vec2(1.0f));
        (void) editor.ok(
          "entity.duplicate",
          core::json::object({{"entity", first}, {"count", static_cast<i64>(MAX_OVERLAY_ENTITIES) + 10}})
        );
        editor.pump(1);
        counting_sink sink = {};
        overlay_walk walk = {};
        CONJURE_CHECK_NO_ALLOCATIONS(walk = emit_bounds(editor.scene(), editor.context().selection(), sink));
        CHECK(walk.visited == MAX_OVERLAY_ENTITIES);
        CHECK(walk.shapes == MAX_OVERLAY_ENTITIES);
        CHECK_FALSE(walk.complete);
        CHECK(sink.lines() == 12 * static_cast<usize>(MAX_OVERLAY_ENTITIES));
    }

    TEST_CASE("regression - prelanding scene-5 entities out of the view spend nothing, so those made last still draw") {
        // The review: the walk took its first 4096 entities in the order they were made, wherever they lay, so the
        // tiles of a 10,000 tile level made last never showed their bounds and nothing said so. An entity out of the
        // view hands over no line, and a walk looks at MAX_OVERLAY_ENTITIES entities before it gives up.
        editor_test::headless_editor editor = {};
        const std::string far = add_sprite(editor, "Far", math::vec3(1000.0f, 0.0f, 0.0f), math::vec2(1.0f));
        constexpr i64 OUT_OF_VIEW = 5000;
        (void) editor.ok("entity.duplicate", core::json::object({{"entity", far}, {"count", OUT_OF_VIEW}}));
        for (const f32 x : {-2.0f, 0.0f, 2.0f}) {
            (void) add_sprite(editor, "Near", math::vec3(x, 0.0f, 0.0f), math::vec2(1.0f));
        }
        editor.pump(1);
        recording_sink sink = {};
        sink.set_view(math::aabb{math::vec3(-10.0f), math::vec3(10.0f)});
        const overlay_walk walk = emit_bounds(editor.scene(), editor.context().selection(), sink);
        CHECK(walk.complete);
        CHECK(walk.visited == static_cast<u32>(OUT_OF_VIEW) + 4);
        CHECK(walk.shapes == 3);
        CHECK(sink.lines().size() == 3 * 12);
        CHECK(sink.asked() == static_cast<usize>(OUT_OF_VIEW) + 4);
        CHECK(sink.extent(overlay_mark::BOUNDS).max.x < 10.0f);
    }

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS

    TEST_CASE("regression - #482 rounded body and collider place the same box as physics") {
        editor_test::headless_editor editor = {};
        const auto box = editor.create_entity("Crate");
        const auto turn = core::json::array({0.0f, 0.0f, 0.707f, 0.707f});
        (void) editor.ok("entity.set_transform", core::json::object({{"entity", box}, {"rotation", turn}}));
        (void) editor.ok("component.add", core::json::object({
          {"entity", box},
          {"type", "box_collider"},
          {"value", core::json::object({
            {"halfExtents", core::json::array({2.0f, 0.25f, 0.5f})},
            {"offset", core::json::array({2.0f, 0.0f, 0.0f})},
            {"rotation", turn},
          })},
        }));
        editor.pump(1);
        convex_hull_cache hulls = {};
        recording_sink sink = {};
        hulls.begin_frame();
        REQUIRE(emit_colliders(editor.scene(), hulls, sink).complete);
        REQUIRE(sink.count(overlay_mark::COLLIDER) == 12);
        const auto extent = sink.extent(overlay_mark::COLLIDER);
        CHECK(glm::length(extent.min - math::vec3(-2.0f, 1.75f, -0.5f)) < 1.0e-5f);
        CHECK(glm::length(extent.max - math::vec3(2.0f, 2.25f, 0.5f)) < 1.0e-5f);

        const auto entity = editor.scene().find_guid(*core::uuid::parse(box));
        auto &collider = CONJURE_REQUIRE_NOT_NULL(editor.scene().world().get<physics::box_collider>(entity));
        collider.rotation = math::quat(0.0f, 0.0f, 0.0f, 0.0f);
        recording_sink refused = {};
        hulls.begin_frame();
        REQUIRE(emit_colliders(editor.scene(), hulls, refused).complete);
        CHECK(refused.lines().empty());
    }

    TEST_CASE("emit_colliders - a joined box follows the scaled and rotated owner exactly once") {
        editor_test::headless_editor editor = {};
        const auto cart = editor.create_entity("Cart");
        const auto rail = editor.create_entity("Rail", cart);
        (void) editor.ok("component.add", core::json::object({{"entity", cart}, {"type", "rigid_body"}}));
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", cart},
          {"position", core::json::array({10.0f, 2.0f, 3.0f})},
          {"rotation", core::json::array({0.0f, 0.0f, 90.0f})},
          {"scale", core::json::array({2.0f, 2.0f, 2.0f})},
        }));
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", rail},
          {"position", core::json::array({2.0f, 0.0f, 0.0f})},
        }));
        (void) editor.ok("component.add", core::json::object({
          {"entity", rail},
          {"type", "box_collider"},
          {"value", core::json::object({
            {"halfExtents", core::json::array({1.0f, 0.5f, 0.25f})},
            {"offset", core::json::array({0.0f, 1.0f, 0.0f})},
          })},
        }));
        editor.pump(1);
        convex_hull_cache hulls = {};
        recording_sink sink = {};
        hulls.begin_frame();
        REQUIRE(emit_colliders(editor.scene(), hulls, sink).complete);
        REQUIRE(sink.count(overlay_mark::COLLIDER) == 12);
        // (2,1,0) in cart space becomes (-2,4,0), and the X and Y extents exchange places.
        CHECK(near(
          sink.extent(overlay_mark::COLLIDER),
          math::aabb{math::vec3(7.0f, 4.0f, 2.5f), math::vec3(9.0f, 8.0f, 3.5f)}
        ));
    }

    TEST_CASE("emit_colliders - Play waits for a whole new assembly but keeps live solids during a load") {
        editor_test::headless_editor editor = {};
        const auto hull = import_collision_mesh(editor, "rail.obj", DENTED_CUBE_OBJ);
        const auto cart = editor.create_entity("Cart");
        const auto rail = editor.create_entity("Rail", cart);
        const auto hood = editor.create_entity("Hood", cart);
        editor.pump(1);
        auto &simulation = CONJURE_REQUIRE_NOT_NULL(editor.context().physics());
        (void) editor.ok("component.add", core::json::object({{"entity", cart}, {"type", "rigid_body"}}));
        for (const auto &part : {cart, rail, hood}) {
            (void) editor.ok("component.add", core::json::object({{"entity", part}, {"type", "box_collider"}}));
        }
        bool live = false;
        SUBCASE("before first creation") {
            REQUIRE(simulation.body_count() == 0);
        }
        SUBCASE("after first creation") {
            simulation.push_transforms(1.0f / 60.0f);
            REQUIRE(simulation.body_count() == 1);
            live = true;
        }
        (void) editor.ok("component.add", core::json::object({
          {"entity", rail},
          {"type", "convex_collider"},
          {"value", core::json::object({{"mesh", hull}})},
        }));
        require_load_queued(editor, hull);
        simulation.push_transforms(1.0f / 60.0f);
        CHECK(simulation.body_count() == (live ? 1u : 0u));
        convex_hull_cache hulls = {};
        hulls.begin_frame();
        recording_sink sink = {};
        const auto shown = emit_colliders(editor.scene(), hulls, sink, &simulation);
        CHECK(shown.shapes == (live ? 3u : 0u));
        CHECK(sink.count(overlay_mark::COLLIDER) == (live ? 36u : 0u));
    }

    TEST_CASE("emit_colliders - Play keeps a cart's live box beside an unavailable owner hull") {
        editor_test::headless_editor editor = {};
        const auto hull = import_collision_mesh(editor, "cart.obj", DENTED_CUBE_OBJ);
        const auto cart = editor.create_entity("Cart");
        const auto wheel = editor.create_entity("Wheel", cart);
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", wheel},
          {"position", core::json::array({3.0f, 0.0f, 0.0f})},
        }));
        (void) editor.ok("component.add", core::json::object({{"entity", cart}, {"type", "rigid_body"}}));
        for (const auto &part : {cart, wheel}) {
            (void) editor.ok("component.add", core::json::object({{"entity", part}, {"type", "box_collider"}}));
        }
        editor.pump(1);
        auto &simulation = CONJURE_REQUIRE_NOT_NULL(editor.context().physics());
        simulation.push_transforms(1.0f / 60.0f);
        REQUIRE(simulation.body_count() == 1);
        (void) editor.ok("component.add", core::json::object({
          {"entity", cart},
          {"type", "convex_collider"},
          {"value", core::json::object({{"mesh", hull}})},
        }));
        require_load_queued(editor, hull);
        simulation.push_transforms(1.0f / 60.0f);
        REQUIRE(simulation.body_count() == 1);
        convex_hull_cache hulls = {};
        hulls.begin_frame();
        recording_sink sink = {};
        const auto shown = emit_colliders(editor.scene(), hulls, sink, &simulation);
        REQUIRE(shown.complete);
        CHECK(shown.shapes == 2);
        CHECK(sink.count(overlay_mark::COLLIDER) == 24);
        CHECK(near(
          sink.extent(overlay_mark::COLLIDER),
          math::aabb{math::vec3(-0.5f), math::vec3(3.5f, 0.5f, 0.5f)}
        ));

        (void) editor.ok("entity.destroy", core::json::object({{"entity", wheel}}));
        require_load_queued(editor, hull);
        simulation.push_transforms(1.0f / 60.0f);
        REQUIRE(simulation.body_count() == 1);
        hulls.begin_frame();
        recording_sink remaining = {};
        const auto after = emit_colliders(editor.scene(), hulls, remaining, &simulation);
        REQUIRE(after.complete);
        CHECK(after.shapes == 1);
        CHECK(remaining.count(overlay_mark::COLLIDER) == 12);
        CHECK(near(remaining.extent(overlay_mark::COLLIDER), math::aabb{math::vec3(-0.5f), math::vec3(0.5f)}));
    }

    TEST_CASE("emit_colliders - a child supplies the joint geometry and keeps its own trigger") {
        editor_test::headless_editor editor = {};
        const auto cart = editor.create_entity("Cart");
        const auto side = editor.create_entity("Side", cart);
        for (const auto *type : {"rigid_body", "joint"}) {
            (void) editor.ok("component.add", core::json::object({{"entity", cart}, {"type", type}}));
        }
        (void) editor.ok("component.add", core::json::object({{"entity", side}, {"type", "box_collider"}}));
        (void) editor.ok("component.add", core::json::object({
          {"entity", side},
          {"type", "sphere_collider"},
          {"value", core::json::object({{"isTrigger", true}})},
        }));
        editor.pump(1);
        convex_hull_cache hulls = {};
        recording_sink sink = {};
        hulls.begin_frame();
        CHECK(emit_colliders(editor.scene(), hulls, sink).complete);
        CHECK(sink.count(overlay_mark::COLLIDER) == 12);
        CHECK(sink.count(overlay_mark::TRIGGER) == 3 * OVERLAY_CIRCLE_SEGMENTS);
        CHECK(sink.count(overlay_mark::JOINT) > 0);

        auto &simulation = CONJURE_REQUIRE_NOT_NULL(editor.context().physics());
        simulation.push_transforms(1.0f / 60.0f);
        const auto ray = editor.ok("physics.raycast", core::json::object({
          {"origin", core::json::array({0.0f, 2.0f, 0.0f})},
          {"direction", core::json::array({0.0f, -1.0f, 0.0f})},
        }));
        CHECK(ray.root()["guid"].as_string() == cart);
        CHECK(ray.root()["part"]["guid"].as_string() == side);
        const auto overlap = editor.ok("physics.overlap_sphere", core::json::object({
          {"center", core::json::array({0.0f, 0.0f, 0.0f})},
          {"radius", 0.2f},
        }));
        REQUIRE(overlap.root()["count"].as_u64() == 1);
        CHECK(overlap.root()["entities"][0]["guid"].as_string() == cart);
        CHECK(overlap.root()["entities"][0]["part"]["guid"].as_string() == side);
    }

    TEST_CASE("regression - #428 the Scene overlay agrees with physics when a parent or child is off") {
        editor_test::headless_editor editor = {};
        const std::string parent = editor.create_entity("Parent");
        const std::string child = editor.create_entity("Child", parent);
        (void) editor.ok("component.add", core::json::object({{"entity", parent}, {"type", "box_collider"}}));
        (void) editor.ok("component.add", core::json::object({{"entity", child}, {"type", "sphere_collider"}}));
        physics::physics_world &simulation = CONJURE_REQUIRE_NOT_NULL(editor.context().physics());
        convex_hull_cache hulls = {};
        const auto check = [&](bool showBox, bool showSphere) {
            editor.pump(1);
            simulation.push_transforms(1.0f / 60.0f);
            recording_sink sink = {};
            const overlay_walk walk = emit_colliders(editor.scene(), hulls, sink);
            CHECK(walk.complete);
            CHECK(walk.shapes == simulation.body_count());
            CHECK(sink.count(overlay_mark::COLLIDER) ==
              (showBox ? 12u : 0u) + (showSphere ? 3 * OVERLAY_CIRCLE_SEGMENTS : 0u));
        };
        const auto toggle = [&](const std::string &guid, bool enabled) {
            (void) editor.ok("entity.set_enabled", core::json::object({{"entity", guid}, {"enabled", enabled}}));
        };
        check(true, true);
        toggle(parent, false);
        check(false, false);
        toggle(child, false);
        toggle(parent, true);
        check(true, false);
        toggle(child, true);
        check(true, true);
    }

    TEST_CASE("emit_colliders - each collider at its entity's transform and its own offset, a trigger's apart") {
        editor_test::headless_editor editor = {};
        const std::string body = editor.create_entity("Body");
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({
            {"entity", body},
            {"position", core::json::array({10.0f, 0.0f, 0.0f})},
            {"scale", core::json::array({2.0f, 2.0f, 2.0f})},
          })
        );
        (void) editor.ok(
          "component.add",
          core::json::object({
            {"entity", body},
            {"type", "box_collider"},
            {"value", core::json::object({
              {"halfExtents", core::json::array({1.0f, 0.5f, 0.25f})},
              {"offset", core::json::array({0.0f, 1.0f, 0.0f})},
            })},
          })
        );
        const std::string ball = editor.create_entity("Ball");
        (void) editor.ok(
          "component.add",
          core::json::object({
            {"entity", ball},
            {"type", "sphere_collider"},
            {"value", core::json::object({{"radius", 1.5f}, {"isTrigger", true}})},
          })
        );
        const std::string pill = editor.create_entity("Pill");
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({{"entity", pill}, {"position", core::json::array({0.0f, 0.0f, -5.0f})}})
        );
        (void) editor.ok(
          "component.add",
          core::json::object({
            {"entity", pill},
            {"type", "capsule_collider"},
            {"value", core::json::object({{"radius", 0.5f}, {"halfHeight", 1.0f}})},
          })
        );
        editor.pump(2);

        recording_sink sink = {};
        convex_hull_cache hulls = {};
        const overlay_walk walk = emit_colliders(editor.scene(), hulls, sink);
        CHECK(walk.complete);
        CHECK(walk.shapes == 3);
        // The sphere is the trigger: its three circles alone.
        CHECK(sink.count(overlay_mark::TRIGGER) == 3 * OVERLAY_CIRCLE_SEGMENTS);
        CHECK(near(
          sink.extent(overlay_mark::TRIGGER),
          math::aabb{math::vec3(-1.5f), math::vec3(1.5f)}
        ));
        // The box: its offset, then its half extents, both scaled by the entity's 2 at x 10.
        const usize capsuleLines = 2 * OVERLAY_CIRCLE_SEGMENTS + 2 * (OVERLAY_CIRCLE_SEGMENTS + 2);
        CHECK(sink.count(overlay_mark::COLLIDER) == 12 + capsuleLines);
        math::aabb box = {};
        math::aabb pillBox = {};
        for (const recorded_line &line : sink.lines()) {
            if (line.mark != overlay_mark::COLLIDER) {
                continue;
            }
            math::aabb &into = line.from.x > 5.0f ? box : pillBox;
            into.expand(line.from);
            into.expand(line.to);
        }
        CHECK(near(box, math::aabb{math::vec3(8.0f, 1.0f, -0.5f), math::vec3(12.0f, 3.0f, 0.5f)}));
        CHECK(near(pillBox, math::aabb{math::vec3(-0.5f, -1.5f, -5.5f), math::vec3(0.5f, 1.5f, -4.5f)}));

        // A disabled entity's collider is not drawn.
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", pill}, {"enabled", false}}));
        editor.pump(1);
        recording_sink without = {};
        CHECK(emit_colliders(editor.scene(), hulls, without).shapes == 2);
        // Nothing allocated on the way.
        counting_sink counted = {};
        overlay_walk steady = {};
        CONJURE_CHECK_NO_ALLOCATIONS(steady = emit_colliders(editor.scene(), hulls, counted));
        CHECK(steady.shapes == 2);
        CHECK(counted.lines() > 0);
    }

    TEST_CASE("emit_colliders - a mesh collider draws its collision mesh's edges once the mesh is loaded") {
        editor_test::headless_editor editor = {};
        const std::string mesh =
          import_collision_mesh(editor, "ramp.obj", "v 0 0 0\nv 2 0 0\nv 0 0 2\nv 0 1 0\nf 1 2 3\nf 1 3 4\n");
        const std::string ground = editor.create_entity("Ground");
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({{"entity", ground}, {"position", core::json::array({0.0f, -1.0f, 0.0f})}})
        );
        (void) editor.ok(
          "component.add",
          core::json::object({
            {"entity", ground},
            {"type", "mesh_collider"},
            {"value", core::json::object({{"mesh", mesh}})},
          })
        );
        // Until its scene loads it the collider draws nothing, as the physics world builds nothing for it.
        convex_hull_cache hulls = {};
        recording_sink unloaded = {};
        CHECK(emit_colliders(editor.scene(), hulls, unloaded).shapes == 0);
        CHECK(unloaded.lines().empty());
        // Once loaded, its two triangles' edges at the entity's place.
        const std::vector<recorded_line> lines = reopen_until_drawn(editor, hulls, 1);
        CHECK(lines.size() == 6);
        math::aabb extent = {};
        for (const recorded_line &line : lines) {
            CHECK(line.mark == overlay_mark::COLLIDER);
            extent.expand(line.from);
            extent.expand(line.to);
        }
        CHECK(near(extent, math::aabb{math::vec3(0.0f, -1.0f, 0.0f), math::vec3(2.0f, 0.0f, 2.0f)}));
        CHECK(hulls.builds() == 0);
    }

    TEST_CASE("emit_colliders - a convex collider draws the hull the physics world collides with, not its mesh") {
        editor_test::headless_editor editor = {};
        const std::string mesh = import_collision_mesh(editor, "dented.obj", DENTED_CUBE_OBJ);
        const std::string rock = editor.create_entity("Rock");
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({
            {"entity", rock},
            {"position", core::json::array({4.0f, 0.0f, 0.0f})},
            {"scale", core::json::array({2.0f, 2.0f, 2.0f})},
          })
        );
        (void) editor.ok(
          "component.add",
          core::json::object({
            {"entity", rock},
            {"type", "convex_collider"},
            {"value", core::json::object({
              {"mesh", mesh},
              {"offset", core::json::array({0.0f, 1.0f, 0.0f})},
              {"isTrigger", true},
            })},
          })
        );
        convex_hull_cache hulls = {};
        const std::vector<recorded_line> lines = reopen_until_drawn(editor, hulls, 1);
        // The cube's twelve edges, never the dent's: its offset, then its 1 unit, scaled by the entity's 2 at x 4.
        CHECK(lines.size() == 12);
        math::aabb extent = {};
        for (const recorded_line &line : lines) {
            CHECK(line.mark == overlay_mark::TRIGGER);
            const math::vec3 along = glm::abs(line.to - line.from);
            const usize axes = (along.x > TOLERANCE ? 1u : 0u) + (along.y > TOLERANCE ? 1u : 0u) +
              (along.z > TOLERANCE ? 1u : 0u);
            CHECK(axes == 1);
            CHECK(glm::length(line.to - line.from) == doctest::Approx(2.0f));
            extent.expand(line.from);
            extent.expand(line.to);
        }
        CHECK(near(extent, math::aabb{math::vec3(3.0f, 1.0f, -1.0f), math::vec3(5.0f, 3.0f, 1.0f)}));
        // Built once: the next frames find it, building and allocating nothing.
        CHECK(hulls.builds() == 1);
        hulls.begin_frame();
        counting_sink counted = {};
        overlay_walk steady = {};
        CONJURE_CHECK_NO_ALLOCATIONS(steady = emit_colliders(editor.scene(), hulls, counted));
        CHECK(steady.shapes == 1);
        CHECK(counted.lines() == 12);
        CHECK(hulls.builds() == 1);
        CHECK(hulls.size() == 1);
    }

    TEST_CASE("regression - prelanding scene-2 a collider out of the view hands over no line, its mesh never walked") {
        // The review: a mesh collider's every triangle was placed and handed to the sink each frame, wherever it lay,
        // so a big collision mesh far from the view cost the Physics overlay its whole size every frame. A body whose
        // world bounds the view cannot show hands over nothing, and its convex hull is never built.
        editor_test::headless_editor editor = {};
        // A strip of 2000 triangles, 1000 squares along x.
        std::string strip = {};
        for (u32 index = 0; index <= 1000; ++index) {
            strip += "v " + std::to_string(index) + " 0 0\nv " + std::to_string(index) + " 0 1\n";
        }
        for (u32 index = 0; index < 1000; ++index) {
            const u32 a = index * 2 + 1;
            strip += "f " + std::to_string(a) + " " + std::to_string(a + 2) + " " + std::to_string(a + 1) + "\n";
            strip += "f " + std::to_string(a + 1) + " " + std::to_string(a + 2) + " " + std::to_string(a + 3) + "\n";
        }
        const std::string mesh = import_collision_mesh(editor, "strip.obj", strip);
        const std::string rocks = import_collision_mesh(editor, "rock.obj", DENTED_CUBE_OBJ);
        const std::string ground = editor.create_entity("Ground");
        (void) editor.ok(
          "component.add",
          core::json::object({
            {"entity", ground},
            {"type", "mesh_collider"},
            {"value", core::json::object({{"mesh", mesh}})},
          })
        );
        const std::string rock = editor.create_entity("Rock");
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({{"entity", rock}, {"position", core::json::array({500.0f, 50.0f, 0.0f})}})
        );
        (void) editor.ok(
          "component.add",
          core::json::object({
            {"entity", rock},
            {"type", "convex_collider"},
            {"value", core::json::object({{"mesh", rocks}})},
          })
        );
        convex_hull_cache hulls = {};
        const std::vector<recorded_line> all = reopen_until_drawn(editor, hulls, 2);
        CHECK(all.size() == 3 * 2000 + 12);

        // A view far from both: each is asked about once and hands over nothing, its hull looked up for nothing.
        hulls.begin_frame();
        const u64 builds = hulls.builds();
        recording_sink away = {};
        away.set_view(math::aabb{math::vec3(-100.0f, 50.0f, -100.0f), math::vec3(-50.0f, 60.0f, -50.0f)});
        const overlay_walk none = emit_colliders(editor.scene(), hulls, away);
        CHECK(none.complete);
        CHECK(none.shapes == 0);
        CHECK(away.lines().empty());
        CHECK(away.asked() == 2);
        CHECK(hulls.builds() == builds);
        // A view over the rock alone: its hull, none of the strip's 6000 edges.
        recording_sink overRock = {};
        overRock.set_view(math::aabb{math::vec3(499.0f, 49.0f, -1.0f), math::vec3(501.0f, 51.0f, 1.0f)});
        CHECK(emit_colliders(editor.scene(), hulls, overRock).shapes == 1);
        CHECK(overRock.lines().size() == 12);
        // A view over a corner of the strip: the whole strip is handed over (its box meets the view).
        recording_sink overStrip = {};
        overStrip.set_view(math::aabb{math::vec3(-1.0f), math::vec3(1.0f)});
        CHECK(emit_colliders(editor.scene(), hulls, overStrip).shapes == 1);
        CHECK(overStrip.lines().size() == 6000);
    }

    TEST_CASE("regression - prelanding scene-3 a body is drawn as the physics world builds it, not by its colliders") {
        // The review: the overlay drew every collider scaled by its entity, a mesh collider on a dynamic body, the
        // box beside a convex collider whose mesh was not loaded, and a trigger collider dashed beside a solid one,
        // none of which the physics world builds. It draws physics::plan_collider_body's body now.
        editor_test::headless_editor editor = {};
        const auto add = [&](const std::string &entity, std::string_view type, core::json::document value) {
            (void) editor.ok(
              "component.add",
              core::json::object({{"entity", entity}, {"type", std::string(type)}, {"value", std::move(value)}})
            );
        };
        const auto place = [&](const std::string &entity, const math::vec3 &position, const math::vec3 &scale) {
            (void) editor.ok(
              "entity.set_transform",
              core::json::object({
                {"entity", entity},
                {"position", core::json::array({position.x, position.y, position.z})},
                {"scale", core::json::array({scale.x, scale.y, scale.z})},
              })
            );
        };
        // A sphere on a stretched entity cannot carry the stretch: built unscaled, its radius 1 about its place.
        const std::string ball = editor.create_entity("Ball");
        place(ball, math::vec3(-20.0f, 0.0f, 0.0f), math::vec3(2.0f, 1.0f, 1.0f));
        add(ball, "sphere_collider", core::json::object({{"radius", 1.0f}}));
        // A box takes the stretch: 2 units across in x.
        const std::string crate = editor.create_entity("Crate");
        place(crate, math::vec3(20.0f, 0.0f, 0.0f), math::vec3(2.0f, 1.0f, 1.0f));
        add(crate, "box_collider", core::json::object({{"halfExtents", core::json::array({1.0f, 1.0f, 1.0f})}}));
        editor.pump(1);
        convex_hull_cache hulls = {};
        recording_sink scaled = {};
        CHECK(emit_colliders(editor.scene(), hulls, scaled).shapes == 2);
        math::aabb ballBox = {};
        math::aabb crateBox = {};
        for (const recorded_line &line : scaled.lines()) {
            math::aabb &into = line.from.x < 0.0f ? ballBox : crateBox;
            into.expand(line.from);
            into.expand(line.to);
        }
        CHECK(near(ballBox, math::aabb{math::vec3(-21.0f, -1.0f, -1.0f), math::vec3(-19.0f, 1.0f, 1.0f)}));
        CHECK(near(crateBox, math::aabb{math::vec3(18.0f, -1.0f, -1.0f), math::vec3(22.0f, 1.0f, 1.0f)}));

        // Mixed trigger flags make no trigger: solid. Both triggers: dashed.
        const std::string mixed = editor.create_entity("Mixed");
        add(mixed, "box_collider", core::json::object({{"isTrigger", true}}));
        add(mixed, "sphere_collider", core::json::object({{"isTrigger", false}}));
        editor.pump(1);
        recording_sink flags = {};
        flags.set_view(math::aabb{math::vec3(-5.0f), math::vec3(5.0f)});
        CHECK(emit_colliders(editor.scene(), hulls, flags).shapes == 1);
        CHECK(flags.count(overlay_mark::TRIGGER) == 0);
        CHECK(flags.count(overlay_mark::COLLIDER) == 12 + 3 * OVERLAY_CIRCLE_SEGMENTS);
        (void) editor.ok(
          "component.set",
          core::json::object({{"entity", mixed}, {"path", "sphere_collider.isTrigger"}, {"value", true}})
        );
        editor.pump(1);
        recording_sink triggers = {};
        triggers.set_view(math::aabb{math::vec3(-5.0f), math::vec3(5.0f)});
        CHECK(emit_colliders(editor.scene(), hulls, triggers).shapes == 1);
        CHECK(triggers.count(overlay_mark::COLLIDER) == 0);
        CHECK(triggers.count(overlay_mark::TRIGGER) == 12 + 3 * OVERLAY_CIRCLE_SEGMENTS);

        // A mesh collider on a dynamic body is dropped; on a static one it is drawn. A box beside a convex collider
        // whose mesh is not loaded waits with it: nothing until the mesh loads. A frame after an edit that names a mesh
        // may load it, so the bodies are placed and seen first, and their meshes named after the last frame.
        const std::string mesh = import_collision_mesh(editor, "plate.obj", "v 0 0 0\nv 1 0 0\nv 0 0 1\nf 1 2 3\n");
        const std::string hull = import_collision_mesh(editor, "dented.obj", DENTED_CUBE_OBJ);
        const std::string falling = editor.create_entity("Falling");
        place(falling, math::vec3(0.0f, 40.0f, 0.0f), math::vec3(1.0f));
        add(falling, "rigid_body", core::json::object({{"motionType", "DYNAMIC"}}));
        const std::string resting = editor.create_entity("Resting");
        place(resting, math::vec3(0.0f, 60.0f, 0.0f), math::vec3(1.0f));
        add(resting, "rigid_body", core::json::object({{"motionType", "STATIC"}}));
        const std::string waiting = editor.create_entity("Waiting");
        place(waiting, math::vec3(0.0f, 80.0f, 0.0f), math::vec3(1.0f));
        add(waiting, "box_collider", core::json::object({}));
        editor.pump(1);
        const math::aabb high{math::vec3(-5.0f, 30.0f, -5.0f), math::vec3(5.0f, 90.0f, 5.0f)};
        recording_sink alone = {};
        alone.set_view(high);
        CHECK(emit_colliders(editor.scene(), hulls, alone).shapes == 1);
        CHECK(alone.lines().size() == 12);
        add(falling, "mesh_collider", core::json::object({{"mesh", mesh}}));
        add(resting, "mesh_collider", core::json::object({{"mesh", mesh}}));
        add(waiting, "convex_collider", core::json::object({{"mesh", hull}}));
        require_load_queued(editor, mesh);
        require_load_queued(editor, hull);
        recording_sink unloaded = {};
        unloaded.set_view(high);
        CHECK(emit_colliders(editor.scene(), hulls, unloaded).shapes == 0);
        CHECK(unloaded.lines().empty());
        // Loaded: the static body's triangle (3 edges) and the box with its hull (12 and 12); the dynamic one nothing.
        (void) reopen_until_drawn(editor, hulls, 5);
        hulls.begin_frame();
        recording_sink loaded = {};
        loaded.set_view(high);
        CHECK(emit_colliders(editor.scene(), hulls, loaded).shapes == 2);
        CHECK(loaded.lines().size() == 3 + 12 + 12);
        for (const recorded_line &line : loaded.lines()) {
            CHECK(line.from.y > 50.0f);
        }
    }

    TEST_CASE("regression - prelanding scene-4 a character is its controller's capsule, its own colliders unused") {
        // The review: the overlay drew no character, and drew the colliders the physics world ignores on one. A
        // character is its capsule (feet at its origin, its scale never applied), whatever colliders it holds.
        editor_test::headless_editor editor = {};
        const std::string player = editor.create_entity("Player");
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({
            {"entity", player},
            {"position", core::json::array({5.0f, 0.0f, 0.0f})},
            {"scale", core::json::array({2.0f, 2.0f, 2.0f})},
          })
        );
        (void) editor.ok(
          "component.add",
          core::json::object({
            {"entity", player},
            {"type", "character_controller"},
            {"value", core::json::object({{"radius", 0.3f}, {"height", 1.8f}})},
          })
        );
        (void) editor.ok(
          "component.add",
          core::json::object({
            {"entity", player},
            {"type", "capsule_collider"},
            {"value", core::json::object({{"radius", 1.0f}, {"halfHeight", 2.0f}})},
          })
        );
        editor.pump(1);
        convex_hull_cache hulls = {};
        recording_sink sink = {};
        const overlay_walk walk = emit_colliders(editor.scene(), hulls, sink);
        CHECK(walk.complete);
        CHECK(walk.shapes == 1);
        CHECK(sink.count(overlay_mark::TRIGGER) == 0);
        CHECK(sink.count(overlay_mark::COLLIDER) == 2 * OVERLAY_CIRCLE_SEGMENTS + 2 * (OVERLAY_CIRCLE_SEGMENTS + 2));
        CHECK(near(
          sink.extent(overlay_mark::COLLIDER),
          math::aabb{math::vec3(4.7f, 0.0f, -0.3f), math::vec3(5.3f, 1.8f, 0.3f)}
        ));
        // Out of the view, nothing.
        recording_sink away = {};
        away.set_view(math::aabb{math::vec3(-10.0f), math::vec3(-8.0f)});
        CHECK(emit_colliders(editor.scene(), hulls, away).shapes == 0);
        CHECK(away.lines().empty());
    }

    TEST_CASE("emit_colliders - a tight line budget shows every box before any hinge") {
        editor_test::headless_editor editor = {};
        for (const auto *name : {"Box A", "Box B", "Box C"}) {
            const auto box = editor.create_entity(name);
            for (const auto *type : {"box_collider", "rigid_body", "joint"}) {
                (void) editor.ok("component.add", core::json::object({{"entity", box}, {"type", type}}));
            }
        }
        convex_hull_cache hulls = {};
        for (const usize spare : {0u, 1u}) {
            recording_sink sink(36 + spare);
            hulls.begin_frame();
            const auto walk = emit_colliders(editor.scene(), hulls, sink);
            CHECK_FALSE(walk.complete);
            CHECK(walk.shapes == 3);
            CHECK(sink.count(overlay_mark::COLLIDER) == 36);
            CHECK(sink.count(overlay_mark::JOINT) == spare);
        }
    }

    TEST_CASE("emit_colliders - a joint shows its stops or length and a missing partner has a warning") {
        editor_test::headless_editor editor = {};
        const std::string load = editor.create_entity("Load");
        for (const auto *type : {"box_collider", "rigid_body", "joint"}) {
            (void) editor.ok("component.add", core::json::object({{"entity", load}, {"type", type}}));
        }
        const auto change = [&](const core::json::document &value) {
            (void) editor.ok("component.set", core::json::object({
              {"entity", load}, {"path", "joint"}, {"value", value},
            }));
        };
        convex_hull_cache hulls = {};
        const auto count = [&](overlay_mark mark) {
            recording_sink sink = {};
            hulls.begin_frame();
            CHECK(emit_colliders(editor.scene(), hulls, sink).complete);
            return sink.count(mark);
        };
        CHECK(count(overlay_mark::JOINT) > OVERLAY_CIRCLE_SEGMENTS);
        change(core::json::object({{"limits", true}, {"minimumAngle", 0.0}}));
        CHECK(count(overlay_mark::JOINT) < OVERLAY_CIRCLE_SEGMENTS);
        CHECK(count(overlay_mark::JOINT) > 8);
        change(core::json::object({{"kind", "SLIDER"}, {"maximumTravel", 3.0}}));
        recording_sink slider = {};
        hulls.begin_frame();
        CHECK(emit_colliders(editor.scene(), hulls, slider).complete);
        CHECK(slider.extent(overlay_mark::JOINT).max.y == doctest::Approx(3.0f));
        change(core::json::object({{"kind", "FIXED"}}));
        CHECK(count(overlay_mark::JOINT) == 3);
        change(core::json::object({{"kind", "DISTANCE"}}));
        CHECK(count(overlay_mark::JOINT) >= 3);
        recording_sink refused(0);
        hulls.begin_frame();
        CHECK_FALSE(emit_colliders(editor.scene(), hulls, refused).complete);
        recording_sink outside = {};
        outside.set_view(math::aabb{math::vec3(10.0f), math::vec3(20.0f)});
        hulls.begin_frame();
        CHECK(emit_colliders(editor.scene(), hulls, outside).complete);
        CHECK(outside.lines().empty());
        change(core::json::object({{"toWorld", false}}));
        CHECK(count(overlay_mark::JOINT) == 0);
        CHECK(count(overlay_mark::MISSING_JOINT) == 2);
        const auto id = editor.scene().world().registry().find(core::string_id("conjure.physics.joint"));
        const auto entity = editor.scene().find_guid(*core::uuid::parse(load));
        CONJURE_REQUIRE_OK(editor.scene().world().set_component_enabled(entity, id, false));
        CHECK(count(overlay_mark::MISSING_JOINT) == 0);
        CHECK(count(overlay_mark::COLLIDER) == 12);
    }

    TEST_CASE("emit_colliders - a component that is switched off draws what the physics world makes without it") {
        editor_test::headless_editor editor = {};
        const auto add = [&](const std::string &entity, std::string_view type, core::json::document value) {
            (void) editor.ok(
              "component.add",
              core::json::object({{"entity", entity}, {"type", std::string(type)}, {"value", std::move(value)}})
            );
        };
        const auto enable = [&editor](const std::string &guid, std::string_view type, bool enabled) {
            const std::optional<core::uuid> parsed = core::uuid::parse(guid);
            REQUIRE(parsed.has_value());
            ecs::world &world = editor.scene().world();
            const ecs::component_id id = world.registry().find(core::string_id(type));
            REQUIRE(id.is_valid());
            CONJURE_REQUIRE_OK(world.set_component_enabled(editor.scene().find_guid(*parsed), id, enabled));
        };
        convex_hull_cache hulls = {};
        const auto drawn = [&editor, &hulls](const math::aabb &view) {
            hulls.begin_frame();
            recording_sink sink = {};
            sink.set_view(view);
            const u32 shapes = emit_colliders(editor.scene(), hulls, sink).shapes;
            CHECK((shapes == 0) == sink.lines().empty());
            return sink.lines().size();
        };
        constexpr usize BOX_LINES = 12;
        constexpr usize SPHERE_LINES = 3 * OVERLAY_CIRCLE_SEGMENTS;
        constexpr usize CAPSULE_LINES = 2 * OVERLAY_CIRCLE_SEGMENTS + 2 * (OVERLAY_CIRCLE_SEGMENTS + 2);
        constexpr usize TRIANGLE_LINES = 3;

        // A mesh collider on a moving body makes nothing while the body is on. Loaded before the switches, which this
        // case makes in the world alone.
        const std::string mesh = import_collision_mesh(editor, "plate.obj", "v 0 0 0\nv 1 0 0\nv 0 0 1\nf 1 2 3\n");
        const std::string plate = editor.create_entity("Plate");
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({{"entity", plate}, {"position", core::json::array({0.0f, 40.0f, 0.0f})}})
        );
        add(plate, "rigid_body", core::json::object({{"motionType", "DYNAMIC"}}));
        add(plate, "mesh_collider", core::json::object({{"mesh", mesh}}));
        const std::string shown = editor.create_entity("Shown");
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({{"entity", shown}, {"position", core::json::array({0.0f, 60.0f, 0.0f})}})
        );
        add(shown, "mesh_collider", core::json::object({{"mesh", mesh}}));
        const std::string pair = editor.create_entity("Pair");
        add(pair, "box_collider", core::json::object({}));
        add(pair, "sphere_collider", core::json::object({}));
        const std::string actor = editor.create_entity("Actor");
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({{"entity", actor}, {"position", core::json::array({20.0f, 0.0f, 0.0f})}})
        );
        add(actor, "character_controller", core::json::object({}));
        add(actor, "box_collider", core::json::object({}));
        (void) reopen_until_drawn(editor, hulls, 3);

        const math::aabb nearPair{math::vec3(-3.0f), math::vec3(3.0f)};
        const math::aabb nearActor{math::vec3(17.0f, -3.0f, -3.0f), math::vec3(23.0f, 3.0f, 3.0f)};
        const math::aabb nearPlate{math::vec3(-3.0f, 38.0f, -3.0f), math::vec3(3.0f, 42.0f, 3.0f)};
        CHECK(drawn(nearPair) == BOX_LINES + SPHERE_LINES);
        enable(pair, "conjure.physics.box_collider", false);
        CHECK(drawn(nearPair) == SPHERE_LINES);
        enable(pair, "conjure.physics.sphere_collider", false);
        CHECK(drawn(nearPair) == 0);
        enable(pair, "conjure.physics.box_collider", true);
        CHECK(drawn(nearPair) == BOX_LINES);

        CHECK(drawn(nearActor) == CAPSULE_LINES);
        enable(actor, "conjure.physics.character_controller", false);
        CHECK(drawn(nearActor) == BOX_LINES);

        CHECK(drawn(nearPlate) == 0);
        enable(plate, "conjure.physics.rigid_body", false);
        CHECK(drawn(nearPlate) == TRIANGLE_LINES);
        enable(plate, "conjure.physics.mesh_collider", false);
        CHECK(drawn(nearPlate) == 0);
    }

    TEST_CASE("convex_hull_cache - one hull a mesh, version and radius, built once and kept") {
        published_mesh rock(box_mesh(math::vec3(0.0f), 0.5f), 1);
        convex_hull_cache hulls = {};
        CHECK(hulls.size() == 0);
        hulls.begin_frame();
        const physics::convex_hull_outline *first = hulls.outline_of(rock.ref(), 0.05f);
        REQUIRE(first != nullptr);
        CHECK(first->corners.size() == 8);
        CHECK(first->edges.size() == 12);
        CHECK(hulls.builds() == 1);
        // Asked again, the same hull, nothing built or allocated.
        const physics::convex_hull_outline *again = nullptr;
        CONJURE_CHECK_NO_ALLOCATIONS(again = hulls.outline_of(rock.ref(), 0.05f));
        CHECK(again == first);
        CHECK(hulls.builds() == 1);
        // Another radius is another hull, and so is the mesh published again (a reload).
        CHECK(hulls.outline_of(rock.ref(), 0.1f) != nullptr);
        CHECK(hulls.builds() == 2);
        rock.republish();
        CHECK(hulls.outline_of(rock.ref(), 0.05f) != nullptr);
        CHECK(hulls.builds() == 3);
        CHECK(hulls.size() == 3);
        // A radius that is not a number finds its hull again too.
        const f32 notANumber = std::numeric_limits<f32>::quiet_NaN();
        hulls.begin_frame();
        (void) hulls.outline_of(rock.ref(), notANumber);
        (void) hulls.outline_of(rock.ref(), notANumber);
        CHECK(hulls.builds() == 4);
        // A mesh not loaded has none and costs no build.
        const assets::asset_ref<physics::collision_mesh_asset> unbound(core::uuid(1, 2));
        CHECK(hulls.outline_of(unbound, 0.05f) == nullptr);
        CHECK(hulls.builds() == 4);
    }

    TEST_CASE("convex_hull_cache - a mesh that makes no hull is kept as none, never built again") {
        const std::array<math::vec3, 3> tiny = {
            math::vec3(0.0f),
            math::vec3(1.0e-6f, 0.0f, 0.0f),
            math::vec3(0.0f, 1.0e-6f, 0.0f),
        };
        const std::array<u32, 3> one = {0, 1, 2};
        core::result<physics::collision_mesh_asset> speck = physics::collision_mesh_asset::from_geometry(tiny, one);
        REQUIRE(speck.has_value());
        published_mesh flat(std::move(speck).value(), 7);
        convex_hull_cache hulls = {};
        hulls.begin_frame();
        CHECK(hulls.outline_of(flat.ref(), 0.0f) == nullptr);
        CHECK(hulls.builds() == 1);
        hulls.begin_frame();
        CHECK(hulls.outline_of(flat.ref(), 0.0f) == nullptr);
        CHECK(hulls.builds() == 1);
        CHECK(hulls.size() == 1);
    }

    TEST_CASE("convex_hull_cache - at most MAX_HULL_BUILDS_PER_FRAME builds a frame, the rest the next frames") {
        std::vector<std::unique_ptr<published_mesh>> meshes = {};
        for (u64 index = 0; index < 6; ++index) {
            meshes.push_back(
              std::make_unique<published_mesh>(box_mesh(math::vec3(static_cast<f32>(index)), 0.5f), index)
            );
        }
        convex_hull_cache hulls = {};
        const auto frame = [&]() {
            hulls.begin_frame();
            usize found = 0;
            for (const std::unique_ptr<published_mesh> &mesh : meshes) {
                found += hulls.outline_of(mesh->ref(), 0.05f) != nullptr ? 1u : 0u;
            }
            return found;
        };
        CHECK(frame() == MAX_HULL_BUILDS_PER_FRAME);
        CHECK(hulls.builds() == MAX_HULL_BUILDS_PER_FRAME);
        CHECK(frame() == meshes.size());
        CHECK(hulls.builds() == meshes.size());
        CHECK(frame() == meshes.size());
        CHECK(hulls.builds() == meshes.size());
    }

    TEST_CASE("regression - prelanding scene-7 more hulls in view than the cache holds: the same ones, none rebuilt") {
        // The review: with more distinct hulls in view than MAX_CACHED_HULLS, the hull drawn longest ago was always
        // one the walk needed later in the same frame, so every frame built hulls again and a changing set flickered.
        // A hull drawn this frame is never evicted: the same ones show every frame, nothing more is built, and the one
        // that finds no place waits.
        std::vector<std::unique_ptr<published_mesh>> meshes = {};
        for (u64 index = 0; index <= MAX_CACHED_HULLS; ++index) {
            meshes.push_back(std::make_unique<published_mesh>(box_mesh(math::vec3(0.0f), 0.5f), index));
        }
        convex_hull_cache hulls = {};
        std::vector<bool> found(meshes.size(), false);
        const auto frame = [&]() {
            hulls.begin_frame();
            usize shown = 0;
            for (usize index = 0; index < meshes.size(); ++index) {
                found[index] = hulls.outline_of(meshes[index]->ref(), 0.05f) != nullptr;
                shown += found[index] ? 1u : 0u;
            }
            return shown;
        };
        // Built MAX_HULL_BUILDS_PER_FRAME a frame until the cache is full.
        const usize warmUp = (MAX_CACHED_HULLS + MAX_HULL_BUILDS_PER_FRAME - 1) / MAX_HULL_BUILDS_PER_FRAME;
        for (usize index = 0; index < warmUp; ++index) {
            (void) frame();
        }
        CHECK(hulls.builds() == MAX_CACHED_HULLS);
        CHECK(hulls.size() == MAX_CACHED_HULLS);
        // Steady: the same MAX_CACHED_HULLS every frame (the last mesh waits), nothing built or allocated.
        const std::vector<bool> first = found;
        for (int index = 0; index < 5; ++index) {
            CAPTURE(index);
            usize shown = 0;
            CONJURE_CHECK_NO_ALLOCATIONS(shown = frame());
            CHECK(shown == MAX_CACHED_HULLS);
            CHECK(found == first);
            CHECK(hulls.waiting() == 1);
            CHECK(hulls.builds() == MAX_CACHED_HULLS);
        }
        CHECK_FALSE(found.back());
        // A frame that no longer draws one of them frees its place for the one that waited.
        hulls.begin_frame();
        for (usize index = 1; index < meshes.size(); ++index) {
            CHECK(hulls.outline_of(meshes[index]->ref(), 0.05f) != nullptr);
        }
        CHECK(hulls.waiting() == 0);
        CHECK(hulls.builds() == MAX_CACHED_HULLS + 1);
    }

    TEST_CASE("convex_hull_cache - full, the hull drawn longest ago gives way") {
        std::vector<std::unique_ptr<published_mesh>> meshes = {};
        for (u64 index = 0; index <= MAX_CACHED_HULLS; ++index) {
            meshes.push_back(std::make_unique<published_mesh>(box_mesh(math::vec3(0.0f), 0.5f), index));
        }
        convex_hull_cache hulls = {};
        // Every mesh but the last, then the first one asked for again.
        for (usize index = 0; index < MAX_CACHED_HULLS; ++index) {
            hulls.begin_frame();
            REQUIRE(hulls.outline_of(meshes[index]->ref(), 0.05f) != nullptr);
        }
        CHECK(hulls.outline_of(meshes[0]->ref(), 0.05f) != nullptr);
        CHECK(hulls.size() == MAX_CACHED_HULLS);
        CHECK(hulls.builds() == MAX_CACHED_HULLS);
        // The last one takes the place of the second (drawn longest ago): the first is still kept, the second is
        // built again.
        hulls.begin_frame();
        CHECK(hulls.outline_of(meshes[MAX_CACHED_HULLS]->ref(), 0.05f) != nullptr);
        CHECK(hulls.size() == MAX_CACHED_HULLS);
        CHECK(hulls.builds() == MAX_CACHED_HULLS + 1);
        CHECK(hulls.outline_of(meshes[0]->ref(), 0.05f) != nullptr);
        CHECK(hulls.builds() == MAX_CACHED_HULLS + 1);
        CHECK(hulls.outline_of(meshes[1]->ref(), 0.05f) != nullptr);
        CHECK(hulls.builds() == MAX_CACHED_HULLS + 2);
    }

#endif
}
