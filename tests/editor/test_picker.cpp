#include "conjure/testing/doctest.h"

#include "conjure/testing/approx.h"

#include "editor_test_support.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "box_test_support.h"
    #include "editor/core/scene_view_items.h"
    #include "conjure/scene/components.h"
#endif

#include "conjure/core/json/document.h"
#include "conjure/core/math.h"
#include "conjure/core/math/ray.h"
#include "conjure/editor/picker.h"

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    #include "conjure/physics/physics_world.h"
#endif

#include <cmath>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// picker.h: broad phase ordering, ties, misses and the narrow phase over scene geometry.

using namespace conjure;
using namespace conjure::editor;

namespace {
    pick_candidate box(u8 seed, const math::vec3 &center, const math::vec3 &halfExtents) {
        pick_candidate candidate = {};
        candidate.guid = core::uuid(seed, seed);
        candidate.worldBounds.min = center - halfExtents;
        candidate.worldBounds.max = center + halfExtents;
        candidate.entity = ecs::entity{seed, 1};
        return candidate;
    }

    math::ray forward_ray(const math::vec3 &origin = math::vec3(0.0f, 0.0f, 10.0f)) {
        math::ray ray = {};
        ray.origin = origin;
        ray.direction = math::vec3(0.0f, 0.0f, -1.0f);
        return ray;
    }
}

TEST_SUITE("editor/picker") {

    TEST_CASE("pick_mode - names round trip") {
        CHECK(to_string(pick_mode::MESH) == "mesh");
        CHECK(parse_pick_mode("bounds") == pick_mode::BOUNDS);
        CHECK(parse_pick_mode("physics") == pick_mode::PHYSICS);
        CHECK_FALSE(parse_pick_mode("laser").has_value());
    }

    TEST_CASE("pick - the nearest box along the ray wins") {
        const std::vector<pick_candidate> candidates = {
            box(1, math::vec3(0.0f, 0.0f, -5.0f), math::vec3(1.0f)),
            box(2, math::vec3(0.0f, 0.0f, 2.0f), math::vec3(1.0f)),
            box(3, math::vec3(0.0f, 0.0f, -20.0f), math::vec3(1.0f)),
        };
        const pick_result result = pick(forward_ray(), candidates, pick_mode::BOUNDS);
        REQUIRE(result.hit);
        CHECK(result.guid == candidates[1].guid);
        CONJURE_CHECK_APPROX(result.distance, 7.0f);
        CONJURE_CHECK_APPROX(result.point, math::vec3(0.0f, 0.0f, 3.0f));
        const core::json::document json = result.to_json();
        CHECK(json.root()["hit"].as_bool());
        CHECK(json.root()["guid"].as_string() == candidates[1].guid.to_string());
        CHECK(json.root()["point"].size() == 3);
    }

    TEST_CASE("pick - a ray that misses every box reports no hit") {
        const std::vector<pick_candidate> candidates = {box(1, math::vec3(5.0f, 0.0f, 0.0f), math::vec3(1.0f))};
        const pick_result result = pick(forward_ray(), candidates, pick_mode::BOUNDS);
        CHECK_FALSE(result.hit);
        CHECK(result.guid.is_null());
        CHECK_FALSE(result.to_json().root()["hit"].as_bool());
        CHECK_FALSE(pick(forward_ray(), {}, pick_mode::MESH).hit);
    }

    TEST_CASE("pick - a tie at the same entry distance goes to the smaller volume") {
        const std::vector<pick_candidate> candidates = {
            box(1, math::vec3(0.0f, 0.0f, 0.0f), math::vec3(5.0f, 5.0f, 1.0f)),
            box(2, math::vec3(0.0f, 0.0f, 0.0f), math::vec3(0.5f, 0.5f, 1.0f)),
        };
        const pick_result result = pick(forward_ray(), candidates, pick_mode::BOUNDS);
        REQUIRE(result.hit);
        CHECK(result.guid == candidates[1].guid);
    }

    TEST_CASE("pick - a ray starting inside a box hits it at distance zero") {
        const std::vector<pick_candidate> candidates = {box(1, math::vec3(0.0f), math::vec3(2.0f))};
        const pick_result result = pick(forward_ray(math::vec3(0.0f)), candidates, pick_mode::BOUNDS);
        REQUIRE(result.hit);
        CHECK(result.distance == doctest::Approx(0.0f));
    }

    TEST_CASE("pick - maxDistance limits the broad phase") {
        const std::vector<pick_candidate> candidates = {box(1, math::vec3(0.0f, 0.0f, -50.0f), math::vec3(1.0f))};
        pick_context context = {};
        context.maxDistance = 10.0f;
        CHECK_FALSE(pick(forward_ray(), candidates, pick_mode::BOUNDS, context).hit);
        context.maxDistance = 100.0f;
        CHECK(pick(forward_ray(), candidates, pick_mode::BOUNDS, context).hit);
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("pick - the reflected strip hits only on the drawn diagonal") {
        editor_test::headless_editor editor = {};
        const auto strip = testing::mirrored_strip(editor);
        const auto &scene = editor.scene();
        const auto candidates = gather_pick_candidates(scene);
        pick_context context = {};
        context.scene = &scene;
        const auto ray = forward_ray(math::vec3(-0.5f, 1.5f, 10.0f));
        const auto hit = pick(ray, candidates, pick_mode::MESH, context);
        REQUIRE(hit.hit);
        CHECK(hit.guid.to_string() == strip);
        CONJURE_CHECK_APPROX(hit.distance, 10.0f);
        const auto beside = forward_ray(math::vec3(0.5f, 0.5f, 10.0f));
        CHECK(pick(beside, candidates, pick_mode::BOUNDS, context).hit);
        CHECK_FALSE(pick(beside, candidates, pick_mode::MESH, context).hit);
    }

    TEST_CASE("pick - a hit on a mesh names the material slot of the part it met") {
        editor_test::headless_editor editor = {};
        const auto sign = editor.create_entity("Sign");
        auto mesh = testing::sign_mesh();
        assets::asset_slot slot = {};
        testing::show_mesh(editor, sign, slot, mesh);
        pick_context context = {};
        context.scene = &editor.scene();
        const auto candidates = gather_pick_candidates(editor.scene());
        const auto at = [&](f32 x, pick_mode mode) {
            return pick(forward_ray(math::vec3(x, 0.3f, 10.0f)), candidates, mode, context);
        };
        // Both triangles of each part, either side of its diagonal.
        for (const f32 x : {0.2f, 1.9f}) {
            CAPTURE(x);
            CHECK(at(x, pick_mode::MESH).materialSlot == std::optional<u32>(0));
            CHECK(at(x - 2.0f, pick_mode::MESH).materialSlot == std::optional<u32>(2));
        }
        const auto boxed = at(1.0f, pick_mode::BOUNDS);
        CHECK(boxed.hit);
        CHECK_FALSE(boxed.materialSlot.has_value());
        CHECK_FALSE(at(5.0f, pick_mode::MESH).materialSlot.has_value());
    }

    TEST_CASE("pick - a tilted reflected mesh gives the drawn depth and inverse transpose normal") {
        editor_test::headless_editor editor = {};
        const auto card = testing::import_box_card(editor);
        const auto parent = editor.create_entity("Mirror");
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", parent}, {"scale", core::json::array({-1, 1, 3})},
        }));
        (void) editor.ok("entity.set_parent", core::json::object({
          {"entity", card.guid}, {"parent", parent}, {"keepWorld", false},
        }));
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", card.guid}, {"rotation", core::json::array({0, 45, 0})},
        }));
        editor.pump(2);
        pick_context context = {};
        context.scene = &editor.scene();
        const auto candidates = gather_pick_candidates(editor.scene());
        const auto ray = forward_ray(math::vec3(-0.5f, 0.0f, 10.0f));
        const auto hit = pick(ray, candidates, pick_mode::MESH, context);
        REQUIRE(hit.hit);
        CHECK(hit.guid.to_string() == card.guid);
        // Local +Z faces the eye and the drawn surface is z = 3x.
        CONJURE_CHECK_APPROX(hit.point, math::vec3(-0.5f, 0.0f, -1.5f));
        CONJURE_CHECK_APPROX(hit.normal, glm::normalize(math::vec3(-3.0f, 0.0f, 1.0f)));
    }

    TEST_CASE("pick - a published interpolated parent moves both the ray target and the precise drag") {
        editor_test::headless_editor editor = {};
        const auto strip = testing::mirrored_strip(editor);
        editor.pump(2);
        auto &scene = editor.scene();
        auto &world = scene.world();
        const auto entity = scene.find_guid(*core::uuid::parse(strip));
        const auto parent = scene.tree().parent_of(entity);
        CONJURE_REQUIRE_OK(world.add<scene::interpolated_transform>(parent, scene::interpolated_transform{}));
        auto &state = CONJURE_REQUIRE_NOT_NULL(world.get<scene::transform_state>(parent));
        state.flags = scene::transform_state_flags::INTERPOLATED_SUBTREE;
        scene_view_items items = {};
        pick_context context = {};
        context.scene = &scene;
        // Two publications with unchanged locals, then the first pose after interpolation stops.
        const auto check = [&](f32 x) {
            items.collect(editor.context(), false, true);
            REQUIRE(items.targets().size() == 1);
            CONJURE_CHECK_APPROX(items.targets().front().pose[3].x, x);
            const auto ray = forward_ray(math::vec3(x - 0.5f, 1.5f, 10.0f));
            CHECK(pick(ray, gather_pick_candidates(scene), pick_mode::MESH, context).hit);
        };
        for (const auto x : {4.0f, 8.0f}) {
            auto &pose = CONJURE_REQUIRE_NOT_NULL(world.get<scene::render_world_transform>(parent));
            pose.matrix = scene.local_transform_of(parent)->to_matrix();
            pose.matrix[3].x = x;
            check(x);
        }
        state.flags = scene::transform_state_flags::NONE;
        // Like propagation on leaving the interpolated subtree, publish the final world matrix.
        CONJURE_REQUIRE_NOT_NULL(world.get<scene::render_world_transform>(parent)).matrix =
          scene.local_transform_of(parent)->to_matrix();
        auto edited = scene.local_transform_of(parent).value();
        edited.position.x = 12.0f;
        CONJURE_REQUIRE_OK(scene.set_local_transform(parent, edited));
        check(12.0f);
    }

    TEST_CASE("find_pick_box - the selection outline encloses the reflected strip before the next sync") {
        editor_test::headless_editor editor = {};
        const auto strip = testing::mirrored_strip(editor);
        const auto &scene = editor.scene();
        const auto entity = scene.find_guid(*core::uuid::parse(strip));
        const auto box = find_pick_box(scene, pick_component_ids(scene), entity);
        REQUIRE(box.has_value());
        REQUIRE(box->drawn);
        const auto bounds = world_box(*box);
        CHECK(bounds.min.x < -0.5f);
        CHECK(bounds.max.y > 1.5f);
        CONJURE_CHECK_APPROX(bounds.max.y, 3.3f / std::sqrt(2.0f));
        CONJURE_CHECK_APPROX(bounds.min.x, -1.1f / std::sqrt(2.0f));
    }
#endif

    TEST_CASE("pick - the narrow phase lets a ray pass through a sprite's empty bounds corner") {
        editor_test::headless_editor editor = {};
        // A large sprite in front, a small one behind: the ray goes through the front bounds but misses the
        // front quad, so the back sprite wins in MESH mode while BOUNDS mode stops at the front.
        const std::string front = editor.create_entity("front");
        const std::string back = editor.create_entity("back");
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({{"entity", front}, {"position", core::json::array({0.0f, 0.0f, 0.0f})}})
        );
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({{"entity", back}, {"position", core::json::array({0.0f, 0.0f, -5.0f})}})
        );
        (void) editor.ok(
          "component.add",
          core::json::object({
            {"entity", front},
            {"type", "sprite"},
            {"value", core::json::object({{"size", core::json::array({1.0f, 1.0f})}})},
          })
        );
        (void) editor.ok(
          "component.add",
          core::json::object({
            {"entity", back},
            {"type", "sprite"},
            {"value", core::json::object({{"size", core::json::array({4.0f, 4.0f})}})},
          })
        );
        editor.pump(2);
        std::vector<pick_candidate> candidates = gather_pick_candidates(editor.scene());
        REQUIRE(candidates.size() == 2);
        // Widen the front candidate's broad-phase box by hand so the ray enters it but misses the 1 x 1 quad.
        for (pick_candidate &candidate : candidates) {
            if (candidate.guid.to_string() == front) {
                candidate.worldBounds.min = math::vec3(-3.0f, -3.0f, -0.01f);
                candidate.worldBounds.max = math::vec3(3.0f, 3.0f, 0.01f);
            }
        }
        math::ray ray = forward_ray(math::vec3(1.5f, 1.5f, 10.0f));
        pick_context context = {};
        context.scene = &editor.scene();
        const pick_result mesh = pick(ray, candidates, pick_mode::MESH, context);
        REQUIRE(mesh.hit);
        CHECK(mesh.guid.to_string() == back);
        const pick_result bounds = pick(ray, candidates, pick_mode::BOUNDS, context);
        REQUIRE(bounds.hit);
        CHECK(bounds.guid.to_string() == front);
        // Through the centre both modes agree on the front sprite.
        const pick_result centre = pick(forward_ray(), candidates, pick_mode::MESH, context);
        REQUIRE(centre.hit);
        CHECK(centre.guid.to_string() == front);
        CONJURE_CHECK_APPROX(centre.distance, 10.0f);
    }

    TEST_CASE("pick - disabled entities are not candidates and maxDistance also bounds narrow-phase hits") {
        editor_test::headless_editor editor = {};
        const std::string front = editor.create_entity("front");
        const std::string child = editor.create_entity("child", front);
        const std::string other = editor.create_entity("other");
        for (const std::string &guid : {front, child, other}) {
            (void) editor.ok(
              "component.add",
              core::json::object({
                {"entity", guid},
                {"type", "sprite"},
                {"value", core::json::object({{"size", core::json::array({1.0f, 1.0f})}})},
              })
            );
        }
        editor.pump(2);
        CHECK(gather_pick_candidates(editor.scene()).size() == 3);
        // Disabling 'front' also makes its child inactive: neither is drawn, so neither can be picked.
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", front}, {"enabled", false}}));
        std::vector<pick_candidate> candidates = gather_pick_candidates(editor.scene());
        REQUIRE(candidates.size() == 1);
        CHECK(candidates[0].guid.to_string() == other);

        // The quad lies 10 units down the ray, but its broad-phase box is widened by hand to start at 5: within a
        // reach of 7 the box is entered while the surface itself is out of reach.
        candidates[0].worldBounds.min = math::vec3(-0.5f, -0.5f, -0.01f);
        candidates[0].worldBounds.max = math::vec3(0.5f, 0.5f, 5.0f);
        pick_context context = {};
        context.scene = &editor.scene();
        context.maxDistance = 7.0f;
        CHECK_FALSE(pick(forward_ray(), candidates, pick_mode::MESH, context).hit);
        const pick_result bounds = pick(forward_ray(), candidates, pick_mode::BOUNDS, context);
        REQUIRE(bounds.hit);
        CONJURE_CHECK_APPROX(bounds.distance, 5.0f);
        context.maxDistance = 20.0f;
        const pick_result mesh = pick(forward_ray(), candidates, pick_mode::MESH, context);
        REQUIRE(mesh.hit);
        CONJURE_CHECK_APPROX(mesh.distance, 10.0f);
    }

    TEST_CASE("pick_bounds - off renderables leave no shape, but an off camera or light keeps its small box") {
        editor_test::headless_editor editor = {};
        const auto guid = editor.create_entity("Lamp");
        for (const auto type : {"mesh_renderer", "sprite"}) {
            (void) editor.ok("component.add", core::json::object({
              {"entity", guid}, {"type", type}, {"enabled", false},
            }));
        }
        editor.pump(2);
        const auto entity = editor.scene().find_guid(core::uuid::parse(guid).value_or(core::uuid::null()));
        CHECK_FALSE(pick_bounds(editor.scene(), entity).has_value());
        CHECK(gather_pick_candidates(editor.scene()).empty());
        const char *icon = "light";
        SUBCASE("camera") {
            icon = "camera";
        }
        SUBCASE("light") {}
        (void) editor.ok("component.add", core::json::object({
          {"entity", guid}, {"type", icon}, {"enabled", false},
        }));
        editor.pump(2);
        const auto boxNow = pick_bounds(editor.scene(), entity);
        REQUIRE(boxNow.has_value());
        CONJURE_CHECK_APPROX(boxNow->extents().x, 0.5f);
        const auto candidates = gather_pick_candidates(editor.scene());
        REQUIRE(candidates.size() == 1);
        pick_context context = {};
        context.scene = &editor.scene();
        CHECK(pick(forward_ray(), candidates, pick_mode::MESH, context).hit);
    }

    TEST_CASE("pick_bounds - one entity's candidate bounds without the gather, none for what the gather skips") {
        editor_test::headless_editor editor = {};
        const std::string sprite = editor.create_entity("sprite");
        const std::string camera = editor.create_entity("camera");
        const std::string empty = editor.create_entity("empty");
        const std::string hidden = editor.create_entity("hidden");
        const std::string gone = editor.create_entity("gone");
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({{"entity", camera}, {"position", core::json::array({3.0f, 1.0f, -2.0f})}})
        );
        for (const std::string &guid : {sprite, hidden, gone}) {
            (void) editor.ok(
              "component.add",
              core::json::object({
                {"entity", guid},
                {"type", "sprite"},
                {"value", core::json::object({{"size", core::json::array({2.0f, 1.0f})}})},
              })
            );
        }
        (void) editor.ok("component.add", core::json::object({{"entity", camera}, {"type", "camera"}}));
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", hidden}, {"enabled", false}}));
        editor.pump(2);
        const scene::scene &scene = editor.scene();
        const auto entity_of = [&](const std::string &guid) {
            const std::optional<core::uuid> parsed = core::uuid::parse(guid);
            REQUIRE(parsed.has_value());
            return scene.find_guid(*parsed);
        };
        const ecs::entity goneEntity = entity_of(gone);
        (void) editor.ok("entity.destroy", core::json::object({{"entity", gone}}));
        editor.pump(1);

        // Every candidate's bounds are its entity's pick_bounds: the sprite's quad, the camera's fixed box.
        const std::vector<pick_candidate> candidates = gather_pick_candidates(scene);
        REQUIRE(candidates.size() == 2);
        for (const pick_candidate &candidate : candidates) {
            CAPTURE(candidate.guid.to_string());
            const std::optional<math::aabb> bounds = pick_bounds(scene, candidate.entity);
            REQUIRE(bounds.has_value());
            CHECK(bounds->min == candidate.worldBounds.min);
            CHECK(bounds->max == candidate.worldBounds.max);
        }
        const std::optional<math::aabb> spriteBounds = pick_bounds(scene, entity_of(sprite));
        REQUIRE(spriteBounds.has_value());
        CONJURE_CHECK_APPROX(spriteBounds->max.x - spriteBounds->min.x, 2.0f);
        CONJURE_CHECK_APPROX(spriteBounds->max.y - spriteBounds->min.y, 1.0f);
        const std::optional<math::aabb> cameraBounds = pick_bounds(scene, entity_of(camera));
        REQUIRE(cameraBounds.has_value());
        CONJURE_CHECK_APPROX(cameraBounds->min.x, 2.5f);
        CONJURE_CHECK_APPROX(cameraBounds->max.z, -1.5f);
        // Nothing drawn or framed, disabled, destroyed, or no entity at all: no bounds, as the gather skips them.
        CHECK_FALSE(pick_bounds(scene, entity_of(empty)).has_value());
        CHECK_FALSE(pick_bounds(scene, entity_of(hidden)).has_value());
        CHECK_FALSE(pick_bounds(scene, goneEntity).has_value());
        CHECK_FALSE(pick_bounds(scene, ecs::entity{}).has_value());

        // With the components looked up once (pick_component_ids), every entity's bounds are the same.
        const pick_components components = pick_component_ids(scene);
        CHECK(components.sprite.is_valid());
        CHECK(components.camera.is_valid());
        for (const std::string &guid : {sprite, camera, empty, hidden}) {
            CAPTURE(guid);
            const std::optional<math::aabb> once = pick_bounds(scene, components, entity_of(guid));
            const std::optional<math::aabb> each = pick_bounds(scene, entity_of(guid));
            REQUIRE(once.has_value() == each.has_value());
            if (once.has_value()) {
                CHECK(once->min == each->min);
                CHECK(once->max == each->max);
            }
        }
        // The ids given are the ones asked about: without the sprite's and the camera's, neither is pickable.
        const pick_components none = {};
        CHECK_FALSE(pick_bounds(scene, none, entity_of(sprite)).has_value());
        CHECK_FALSE(pick_bounds(scene, none, entity_of(camera)).has_value());
    }

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    TEST_CASE("physics.raycast - Edit queries follow moves and removals without stepping Play") {
        editor_test::headless_editor editor = {};
        auto &simulation = CONJURE_REQUIRE_NOT_NULL(editor.context().physics());
        const auto box = editor.create_entity("Crate");
        (void) editor.ok("component.add", core::json::object({{"entity", box}, {"type", "box_collider"}}));
        const auto ray = [](f32 x) {
            return core::json::object({
              {"origin", core::json::array({x, 0.0f, 5.0f})}, {"direction", core::json::array({0.0f, 0.0f, -1.0f})},
            });
        };
        const auto revision = editor.context().revision();
        CHECK(editor.ok("physics.raycast", ray(0.0f)).root()["guid"].as_string() == box);
        CHECK(editor.context().revision() == revision);
        CHECK(simulation.body_count() == 0);
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", box}, {"position", core::json::array({3.0f, 0.0f, 0.0f})},
        }));
        CHECK_FALSE(editor.ok("physics.raycast", ray(0.0f)).root()["hit"].as_bool());
        auto all = ray(3.0f);
        all.set("all", true);
        CHECK(editor.ok("physics.raycast", all).root()["hits"][0]["guid"].as_string() == box);
        (void) editor.ok("history.undo");
        CHECK(editor.ok("physics.raycast", ray(0.0f)).root()["guid"].as_string() == box);
        (void) editor.ok("history.redo");
        CHECK(editor.ok("physics.raycast", ray(3.0f)).root()["guid"].as_string() == box);
        (void) editor.ok("entity.destroy", core::json::object({{"entity", box}}));
        CHECK_FALSE(editor.ok("physics.raycast", ray(3.0f)).root()["hit"].as_bool());
        CHECK(simulation.body_count() == 0);
    }

    TEST_CASE("physics.raycast - Edit reports active colliders in distance order") {
        editor_test::headless_editor editor = {};
        const auto farBox = editor.create_entity("Far");
        const auto nearBox = editor.create_entity("Near");
        (void) editor.ok("component.add", core::json::object({{"entity", farBox}, {"type", "box_collider"}}));
        (void) editor.ok("component.add", core::json::object({{"entity", nearBox}, {"type", "box_collider"}}));
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", nearBox}, {"position", core::json::array({0.0f, 0.0f, 2.0f})},
        }));
        const auto args = core::json::object({
          {"origin", core::json::array({0.0f, 0.0f, 5.0f})}, {"direction", core::json::array({0.0f, 0.0f, -1.0f})},
          {"all", true},
        });
        const auto both = editor.ok("physics.raycast", args);
        REQUIRE(both.root()["hits"].size() == 2);
        CHECK(both.root()["hits"][0]["guid"].as_string() == nearBox);
        CHECK(both.root()["hits"][1]["guid"].as_string() == farBox);
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", nearBox}, {"enabled", false}}));
        const auto one = editor.ok("physics.raycast", args);
        REQUIRE(one.root()["hits"].size() == 1);
        CHECK(one.root()["guid"].as_string() == farBox);
    }

    TEST_CASE("physics.overlap_sphere - Edit trigger and ignore filters apply before Play") {
        editor_test::headless_editor editor = {};
        const auto trigger = editor.create_entity("Volume");
        (void) editor.ok("component.add", core::json::object({
          {"entity", trigger}, {"type", "box_collider"}, {"value", core::json::object({{"isTrigger", true}})},
        }));
        auto args = core::json::object({{"center", core::json::array({0.0f, 0.0f, 0.0f})}, {"radius", 1.0f}});
        CHECK(editor.ok("physics.overlap_sphere", args).root()["count"].as_u64() == 0);
        args.set("includeTriggers", true);
        const auto found = editor.ok("physics.overlap_sphere", args);
        REQUIRE(found.root()["count"].as_u64() == 1);
        CHECK(found.root()["entities"][0]["guid"].as_string() == trigger);
        args.set("ignore", std::string_view(trigger));
        CHECK(editor.ok("physics.overlap_sphere", args).root()["count"].as_u64() == 0);
    }

    TEST_CASE("view.pick - physics uses the joined part in Edit and the simulation from Play onwards") {
        editor_test::headless_editor editor = {};
        const auto owner = editor.create_entity("Table");
        const auto child = editor.create_entity("Leg", owner);
        (void) editor.ok("component.add", core::json::object({{"entity", owner}, {"type", "rigid_body"}}));
        (void) editor.ok("component.add", core::json::object({{"entity", child}, {"type", "box_collider"}}));
        const auto args = core::json::object({
          {"mode", "physics"}, {"origin", core::json::array({0.0f, 0.0f, 5.0f})},
          {"direction", core::json::array({0.0f, 0.0f, -1.0f})},
        });
        auto &simulation = CONJURE_REQUIRE_NOT_NULL(editor.context().physics());
        CHECK(editor.ok("view.pick", args).root()["guid"].as_string() == child);
        const auto before = editor.context().query_physics();
        CONJURE_REQUIRE_OK(before);
        CHECK(before.value() != &simulation);
        const auto ownerHit = editor.ok("physics.raycast", core::json::object({
          {"origin", core::json::array({0.0f, 0.0f, 5.0f})}, {"direction", core::json::array({0.0f, 0.0f, -1.0f})},
        }));
        CHECK(ownerHit.root()["guid"].as_string() == owner);
        CHECK(ownerHit.root()["part"]["guid"].as_string() == child);
        const auto repeated = editor.context().query_physics();
        CONJURE_REQUIRE_OK(repeated);
        CHECK(repeated.value() == before.value());
        CHECK(simulation.body_count() == 0);
        (void) editor.ok("play.start");
        (void) editor.ok("play.pause");
        const auto during = editor.context().query_physics();
        CONJURE_REQUIRE_OK(during);
        CHECK(during.value() == &simulation);
        (void) editor.ok("play.step", core::json::object({{"fixedSteps", 1}}));
        CHECK(simulation.body_count() == 1);
        CHECK(editor.ok("view.pick", args).root()["guid"].as_string() == child);
        (void) editor.ok("play.stop");
        CHECK(editor.ok("view.pick", args).root()["guid"].as_string() == child);
        (void) editor.ok("scene.new", core::json::object({{"name", "fresh"}, {"discard", true}}));
        CHECK_FALSE(editor.ok("view.pick", args).root()["hit"].as_bool());
    }

    TEST_CASE("pick - physics selects the joined child under the ray") {
        editor_test::headless_editor editor = {};
        const auto owner = editor.create_entity("Table");
        const auto leg = editor.create_entity("Leg", owner);
        (void) editor.ok("component.add", core::json::object({{"entity", owner}, {"type", "rigid_body"}}));
        (void) editor.ok("component.add", core::json::object({{"entity", leg}, {"type", "box_collider"}}));
        editor.pump(1);
        pick_context context = {};
        context.scene = &editor.scene();
        context.physics = editor.context().physics();
        REQUIRE(context.physics != nullptr);
        editor.context().physics()->push_transforms(1.0f / 60.0f);
        const auto picked = pick(forward_ray(), {}, pick_mode::PHYSICS, context);
        REQUIRE(picked.hit);
        CHECK(picked.guid.to_string() == leg);
    }
#endif

    TEST_CASE("pick - physics mode delegates to the physics world and misses without bodies") {
        editor_test::headless_editor editor = {};
        pick_context context = {};
        context.scene = &editor.scene();
        context.physics = editor.context().physics();
        const std::vector<pick_candidate> candidates = {box(1, math::vec3(0.0f), math::vec3(1.0f))};
        // The candidates are ignored in PHYSICS mode: no body exists, so nothing is hit.
        CHECK_FALSE(pick(forward_ray(), candidates, pick_mode::PHYSICS, context).hit);
        pick_context noPhysics = {};
        noPhysics.scene = &editor.scene();
        CHECK_FALSE(pick(forward_ray(), candidates, pick_mode::PHYSICS, noPhysics).hit);
    }

    TEST_CASE("regression - F514 view.pick without an aspect builds its ray with the viewport's aspect") {
        editor_test::headless_editor editor = {};
        (void) editor.ok(
          "view.set_camera",
          core::json::object({
            {"position", core::json::array({0.0f, 0.0f, 10.0f})},
            {"target", core::json::array({0.0f, 0.0f, 0.0f})},
          })
        );
        // Headless sessions keep 16:9 until a viewport reports its shape.
        const core::json::document headless = editor.ok("view.pick", core::json::object({{"x", 0.9f}, {"y", 0.5f}}));
        const math::ray wide = editor.context().camera().screen_ray(math::vec2(0.9f, 0.5f), 16.0f / 9.0f);
        CHECK(headless.root()["ray"]["direction"][0].as_f32() == doctest::Approx(wide.direction.x).epsilon(1.0e-4));
        editor.context().set_viewport_aspect(1.0f);
        const core::json::document square = editor.ok("view.pick", core::json::object({{"x", 0.9f}, {"y", 0.5f}}));
        const math::ray expected = editor.context().camera().screen_ray(math::vec2(0.9f, 0.5f), 1.0f);
        const core::json::value direction = square.root()["ray"]["direction"];
        CHECK(direction[0].as_f32() == doctest::Approx(expected.direction.x).epsilon(1.0e-4));
        CHECK(direction[1].as_f32() == doctest::Approx(expected.direction.y).epsilon(1.0e-4));
        CHECK(direction[2].as_f32() == doctest::Approx(expected.direction.z).epsilon(1.0e-4));
        CHECK(direction[0].as_f32() != doctest::Approx(wide.direction.x).epsilon(1.0e-4));
        // An explicit aspect still wins.
        const core::json::document given = editor.ok(
          "view.pick",
          core::json::object({{"x", 0.9f}, {"y", 0.5f}, {"aspect", 16.0f / 9.0f}})
        );
        CHECK(given.root()["ray"]["direction"][0].as_f32() == doctest::Approx(wide.direction.x).epsilon(1.0e-4));
    }
}
