#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/approx.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"

#include "game_ui/hud_test_support.h"

#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/editor/editor_camera.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/editor/screenshot_service.h"
#include "conjure/editor/user_settings.h"
#include "conjure/engine/application.h"
#include "conjure/engine/aspect_ratio.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/game_screen.h"
#include "conjure/engine/ui_event_router.h"
#include "conjure/platform/window.h"
#include "editor/core/scene_view.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/testing/test_environment.h"
    #include "renderer_test_support.h"

    #include "conjure/assets/asset_manager.h"
    #include "conjure/assets/asset_ref.h"
    #include "conjure/assets/asset_slot.h"
    #include "conjure/assets/asset_types.h"
    #include "conjure/core/image.h"
    #include "conjure/core/platform_detect.h"
    #include "conjure/core/random.h"
    #include "conjure/core/string_id.h"
    #include "conjure/ecs/world.h"
    #include "conjure/engine/engine_time.h"
    #include "conjure/engine/main_camera.h"
    #include "conjure/renderer/camera.h"
    #include "conjure/renderer/components.h"
    #include "conjure/renderer/mesh_asset.h"
    #include "conjure/renderer/render_settings.h"
    #include "conjure/renderer/render_scene.h"
    #include "conjure/renderer/render_target.h"
    #include "conjure/renderer/renderer.h"
    #include "conjure/rhi/texture_format.h"
    #include "conjure/scene/components.h"
    #include "conjure/ui/context.h"
    #include "conjure/ui/draw_data.h"
    #include "conjure/ui/ui_document.h"
    #include "conjure/ui/ui_runtime.h"
    #include "editor/core/box_select.h"
    #include "editor/core/scene_view_items.h"
    #include "engine/subsystems/renderer_components.h"
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

// editor/core/scene_view.h (docs/design/04_editor.md 3.8, 3.10; code sweep F104): the editor's own pictures of
// the scene. The view built from the editor camera must be the camera picking and the gizmos use, a
// screenshot's camera name must resolve to the view the engine would draw, and a scene_view must own its render
// target through resizes, releases, format changes and an engine that went away; a screenshot's target is
// display-referred (docs/design/19_ui_system.md 13.3). The [gpu] cases use software adapters to compare the
// Game panel's picture with the runtime's (#404) and to read the PNGs written by view.screenshot.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::testing;

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

namespace {
    /// <summary>
    /// A headless engine with the renderer on the null device (the editor's own headless start has none).
    /// </summary>
    [[nodiscard]] engine::application_desc null_rendering_desc() {
        engine::application_desc desc = {};
        desc.config = engine::engine_config::headless_defaults();
        desc.config.scripting.enabled = false;
        desc.config.rendering.enabled = true;
        desc.config.rendering.backend = engine::rhi_backend_choice::NULL_DEVICE;
        desc.config.rendering.gpuValidation = engine::gpu_validation_level::OFF;
        desc.config.logLevel = core::log_level::WARN;
        return desc;
    }

    /// <summary>
    /// How many pixels of two pictures differ, the rectangle that holds them, and the largest step of a channel.
    /// </summary>
    [[nodiscard]] std::string differing_pixels(const core::image &first, const core::image &second) {
        if (first.width() != second.width() || first.height() != second.height()) {
            return "the sizes differ";
        }
        u32 count = 0;
        i32 step = 0;
        math::uvec2 least(first.width(), first.height());
        math::uvec2 most(0u);
        for (u32 y = 0; y < first.height(); ++y) {
            for (u32 x = 0; x < first.width(); ++x) {
                const core::rgba8 one = first.pixel(x, y);
                const core::rgba8 two = second.pixel(x, y);
                const i32 furthest = std::max({std::abs(one.r - two.r), std::abs(one.g - two.g),
                  std::abs(one.b - two.b), std::abs(one.a - two.a)});
                if (furthest > 0) {
                    ++count;
                    step = std::max(step, furthest);
                    least = glm::min(least, math::uvec2(x, y));
                    most = glm::max(most, math::uvec2(x, y));
                }
            }
        }
        return std::format(
          "{} pixels differ, from {}, {} to {}, {}, by {} at most", count, least.x, least.y, most.x, most.y, step
        );
    }

    /// <summary>
    /// True when no channel differs by more than one of its 256 steps. A glyph is filtered from another place in its
    /// page when more text was drawn before it, which may round the last step the other way.
    /// </summary>
    [[nodiscard]] bool same_picture(const core::image &first, const core::image &second) {
        return first.width() == second.width() && first.height() == second.height() &&
          std::ranges::equal(first.pixels(), second.pixels(), [](std::byte one, std::byte two) {
              return std::abs(std::to_integer<i32>(one) - std::to_integer<i32>(two)) <= 1;
          });
    }

    [[nodiscard]] std::string add_camera(
      editor_test::headless_editor &editor,
      std::string_view name,
      core::json::document camera,
      const math::vec3 &position
    ) {
        const std::string guid = editor.create_entity(name);
        (void) editor.ok(
          "component.add",
          core::json::object({{"entity", guid}, {"type", "camera"}, {"value", std::move(camera)}})
        );
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({
            {"entity", guid},
            {"position", core::json::array({position.x, position.y, position.z})},
          })
        );
        return guid;
    }

    /// <summary>
    /// A post_process component on an entity that overrides both of its groups with values unlike the defaults.
    /// </summary>
    void add_overrides(editor_test::headless_editor &editor, std::string_view guid) {
        (void) editor.ok(
          "component.add",
          core::json::object({
            {"entity", guid},
            {"type", "post_process"},
            {"value", core::json::object({
               {"overridePostProcess", true},
               {"overrideSsao", true},
               {"postProcess", core::json::object({{"bloomIntensity", 0.3}, {"tonemap", "AGX"}})},
               {"ssao", core::json::object({{"radius", 2.5}})},
             })},
          })
        );
    }

    /// <summary>
    /// The live entity of the scene's world a guid names, the null entity when none has it; the guid must parse.
    /// </summary>
    [[nodiscard]] ecs::entity entity_of(editor_test::headless_editor &editor, std::string_view guid) {
        const std::optional<core::uuid> parsed = core::uuid::parse(guid);
        REQUIRE(parsed.has_value());
        return editor.scene().find_guid(*parsed);
    }

    /// <summary>
    /// The view renderer_subsystem::extract builds for a scene camera entity: renderer::make_camera_view over the
    /// entity's camera, render transform and post_process component (when it has one that is on), with DRAW_DEBUG.
    /// </summary>
    [[nodiscard]] renderer::render_view extracted_view(
      editor_test::headless_editor &editor,
      std::string_view guid,
      renderer::render_target_id target
    ) {
        const ecs::entity entity = entity_of(editor, guid);
        REQUIRE_FALSE(entity.is_null());
        // Not const: the transform is read with get<const ...>, which leaves its column unstamped.
        ecs::world &world = editor.scene().world();
        const ecs::component_registry &components = editor.context().components();
        const ecs::component_id cameraId = components.find(core::string_id(renderer::CAMERA_COMPONENT_TYPE_NAME));
        const ecs::component_id overridesId =
          components.find(core::string_id(renderer::POST_PROCESS_COMPONENT_TYPE_NAME));
        REQUIRE(world.has_raw(entity, cameraId));
        const auto *camera = static_cast<const renderer::camera_component *>(world.get_raw(entity, cameraId));
        const auto *overrides = world.is_component_enabled(entity, overridesId)
          ? static_cast<const renderer::post_process_component *>(world.get_raw(entity, overridesId))
          : nullptr;
        const scene::render_world_transform *transform = world.get<const scene::render_world_transform>(entity);
        REQUIRE(transform != nullptr);
        renderer::render_view view = renderer::make_camera_view(*camera, transform->matrix, target, overrides);
        view.flags |= renderer::view_flags::DRAW_DEBUG;
        return view;
    }

    /// <summary>
    /// The settings and flags of two views agree: what the camera layer and the shading put into a view.
    /// </summary>
    void check_same_settings(const renderer::render_view &actual, const renderer::render_view &expected) {
        CHECK(actual.settingsOverride == expected.settingsOverride);
        CHECK(actual.postProcess == expected.postProcess);
        CHECK(actual.ssao == expected.ssao);
        CHECK(actual.flags == expected.flags);
        CHECK(actual.debugMode == expected.debugMode);
    }

    [[nodiscard]] ecs::entity scene_view_scaled_tip(editor_test::headless_editor &editor) {
        auto &scene = editor.scene();
        const auto root = scene.create_entity(core::string_id("Scale"));
        CONJURE_REQUIRE_OK(root);
        const auto child = scene.create_entity(core::string_id("Rotate"), root.value());
        CONJURE_REQUIRE_OK(child);
        const auto tip = scene.create_entity(core::string_id("Tip"), child.value());
        CONJURE_REQUIRE_OK(tip);
        math::transform scale = {};
        scale.scale.z = 10.0f;
        math::transform turn = {};
        turn.rotation = glm::angleAxis(math::radians(90.0f), math::vec3(0.0f, 1.0f, 0.0f));
        math::transform offset = {};
        offset.position = math::vec3(500.0f, 100.0f, 0.0f);
        CONJURE_REQUIRE_OK(scene.set_local_transform(root.value(), scale));
        CONJURE_REQUIRE_OK(scene.set_local_transform(child.value(), turn));
        CONJURE_REQUIRE_OK(scene.set_local_transform(tip.value(), offset));
        editor.context().camera().set_look_at(math::vec3(0.0f, 0.0f, 10.0f), math::vec3(0.0f));
        editor.pump(2);
        return tip.value();
    }

    // Every sample reuses the panel's collection. No pump between changes, so a writer and
    // the preceding read may otherwise share the same ECS change-detection stamp.
    struct reach_fixture {
        editor_test::headless_editor editor = {};
        scene_view_items kept = {};

        reach_fixture() {
            editor.context().debug_draw().icons = true;
            editor.context().camera().set_look_at(math::vec3(0, 0, 10), math::vec3(0));
        }

        void place(ecs::entity target, f32 z) {
            scene::local_transform pose = {};
            pose.position.z = z;
            CONJURE_REQUIRE_OK(editor.scene().set_local_transform(target, pose));
        }

        [[nodiscard]] ecs::entity add(f32 z) {
            const auto result = editor.scene().create_entity(core::string_id("Marker"));
            CONJURE_REQUIRE_OK(result);
            place(result.value(), z);
            return result.value();
        }

        [[nodiscard]] f32 sample() {
            kept.collect(editor.context());
            return editor.context().camera().far_plane();
        }

        template<class T>
        [[nodiscard]] T &edit(ecs::entity target) {
            return CONJURE_REQUIRE_NOT_NULL(editor.scene().world().get<T>(target));
        }
    };

    [[nodiscard]] renderer::mesh_asset distant_face(f32 z) {
        renderer::mesh_geometry data = {};
        data.positions = {{-1.0f, 0.0f, z}, {1.0f, 0.0f, z}, {0.0f, 1.0f, z}};
        data.indices = {0, 1, 2};
        auto result = renderer::mesh_asset::from_geometry(data);
        CONJURE_REQUIRE_OK(result);
        return std::move(result.value());
    }

    // Publish through the slot a component already points to, just as the manager does when
    // a load finishes. No writes to the world and no strong asset handle in the view.
    void publish_face(assets::asset_slot &slot, renderer::mesh_asset &face) {
        slot.object.store(&face);
        slot.version.fetch_add(1);
        slot.state.store(assets::asset_state::LOADED);
    }

    [[nodiscard]] renderer::mesh_renderer_component showing(assets::asset_slot &slot) {
        renderer::mesh_renderer_component model = {};
        model.mesh = assets::asset_ref<renderer::mesh_asset>(slot.id, &slot);
        return model;
    }

    // The tile sits at z = 0, five metres in front of the new pose. It also lies beyond the old pose's
    // kilometre limit. Drawing it needs both this frame's view matrix and this frame's distance origin.
    struct camera_picture {
        editor_test::headless_editor editor{editor_test::offscreen_options("")};
        std::string camera = add_camera(editor, "Lens", core::json::object({{"isMain", true}}), math::vec3(0.0f));
        std::string tile = editor.create_entity("Tile");

        camera_picture() {
            (void) editor.ok("entity.set_transform", core::json::object({
              {"entity", tile}, {"position", core::json::array({2000, 0, 0})}
            }));
        }

        void move(std::string_view guid) {
            (void) editor.ok("component.set", core::json::object({
              {"entity", guid}, {"path", "transform.position"}, {"value", core::json::array({2000, 0, 5})}
            }));
        }

        void check_first_frame() {
            auto &context = editor.context();
            auto &drawing = CONJURE_REQUIRE_NOT_NULL(context.renderer());
            // Supply geometry in memory, without pumping a frame to load a mesh from disk.
            const assets::asset_id id = core::uuid::generate();
            const auto mesh = drawing.upload_mesh(id, renderer::mesh_asset::unit_cube());
            REQUIRE(mesh.is_valid());
            renderer::mesh_renderer_component model = {};
            model.mesh = assets::asset_ref<renderer::mesh_asset>(id);
            CONJURE_REQUIRE_OK(context.world().add<renderer::mesh_renderer_component>(entity_of(editor, tile), model));

            auto game = make_renderer_screenshot_backend(context, drawing);
            auto named = make_renderer_screenshot_backend(context, drawing);
            screenshot_request first = {};
            first.camera = "game";
            first.width = 64;
            first.height = 64;
            screenshot_request second = first;
            second.camera = camera;
            const u64 before = drawing.frame_count();
            CONJURE_REQUIRE_OK(game->begin(first));
            CONJURE_REQUIRE_OK(named->begin(second));
            auto &app = context.engine();
            CONJURE_REQUIRE_OK(app.step_frame(0.5 * static_cast<f64>(app.time().fixedDeltaTime)));
            CHECK(drawing.frame_count() == before + 1);
            REQUIRE(game->frame_rendered(first));
            REQUIRE(named->frame_rendered(second));
            CHECK(drawing.stats().viewsRendered == 2);
            CHECK(drawing.stats().instancesCulled == 0);
            CHECK(drawing.stats().instancesDrawn >= 2);
            CONJURE_REQUIRE_OK(game->capture(first));
            CONJURE_REQUIRE_OK(named->capture(second));
            drawing.release_mesh(mesh);
        }
    };
}

TEST_SUITE("editor/scene_view") {

    TEST_CASE("scene_view_items - creating a distant root extends the kept reach") {
        reach_fixture view = {};
        REQUIRE(view.sample() == 1000.0f);
        (void) view.add(-3000.0f);
        CHECK(view.sample() > 3000.0f);
    }

    TEST_CASE("scene_view_items - deleting the last distant root contracts the kept reach") {
        reach_fixture view = {};
        const auto root = view.add(-3000.0f);
        REQUIRE(view.sample() > 3000.0f);
        CONJURE_REQUIRE_OK(view.editor.scene().destroy_now(root));
        CHECK(view.sample() == 1000.0f);
    }

    TEST_CASE("scene_view_items - moving a subtree to a different parent replaces the placed boxes") {
        reach_fixture view = {};
        const auto a = view.add(0.0f);
        const auto b = view.add(-2500.0f);
        const auto child = view.add(-2000.0f);
        auto &scene = view.editor.scene();
        CONJURE_REQUIRE_OK(scene.set_parent(child, a, scene::reparent_mode::KEEP_LOCAL));
        REQUIRE(view.sample() < 3000.0f);
        CONJURE_REQUIRE_OK(scene.set_parent(child, b, scene::reparent_mode::KEEP_LOCAL));
        CHECK(view.sample() > 4500.0f);
    }

    TEST_CASE("scene_view_items - editing a parent transform moves the far tip without a frame pump") {
        reach_fixture view = {};
        const auto root = view.add(-500.0f);
        const auto child = view.add(-500.0f);
        CONJURE_REQUIRE_OK(view.editor.scene().set_parent(child, root, scene::reparent_mode::KEEP_LOCAL));
        REQUIRE(view.sample() < 1100.0f);
        view.place(root, -4000.0f);
        CHECK(view.sample() > 4500.0f);
        view.place(root, -2000.0f);
        CHECK(view.sample() == doctest::Approx(2510.0f * 1.01f));
    }

    TEST_CASE("scene_view_items - editing local bounds updates the farthest corner") {
        reach_fixture view = {};
        const auto root = view.add(0.0f);
        CONJURE_REQUIRE_OK(view.editor.scene().world().add<scene::local_bounds>(root, scene::local_bounds{}));
        REQUIRE(view.sample() == 1000.0f);
        view.edit<scene::local_bounds>(root).box =
          math::aabb::from_center_extents(math::vec3(0.0f), math::vec3(0, 0, 3000));
        CHECK(view.sample() > 3000.0f);
    }

    TEST_CASE("scene_view_items - changing the mesh binding updates reach at equal publication versions") {
        auto small = distant_face(-50.0f);
        auto large = distant_face(-5000.0f);
        assets::asset_slot a = {};
        assets::asset_slot b = {};
        a.id = core::uuid(475, 1);
        b.id = core::uuid(475, 2);
        publish_face(a, small);
        publish_face(b, large);
        reach_fixture view = {};
        const auto root = view.add(0.0f);
        CONJURE_REQUIRE_OK(view.editor.scene().world().add<renderer::mesh_renderer_component>(root, showing(a)));
        REQUIRE(view.sample() == 1000.0f);
        view.edit<renderer::mesh_renderer_component>(root).mesh = showing(b).mesh;
        CHECK(view.sample() > 5000.0f);
    }

    TEST_CASE("scene_view_items - a mesh finishing its first load replaces the framing box") {
        auto large = distant_face(-5000.0f);
        assets::asset_slot slot = {};
        slot.id = core::uuid(475, 1);
        reach_fixture view = {};
        const auto root = view.add(0.0f);
        CONJURE_REQUIRE_OK(view.editor.scene().world().add<renderer::mesh_renderer_component>(root, showing(slot)));
        REQUIRE(view.sample() == 1000.0f);
        publish_face(slot, large);
        CHECK(view.sample() > 5000.0f);
    }

    TEST_CASE("scene_view_items - reimport and withdrawal replace a resident mesh without a component write") {
        auto small = distant_face(-2500.0f);
        auto large = distant_face(-5000.0f);
        assets::asset_slot slot = {};
        slot.id = core::uuid(475, 1);
        publish_face(slot, small);
        reach_fixture view = {};
        const auto root = view.add(0.0f);
        CONJURE_REQUIRE_OK(view.editor.scene().world().add<renderer::mesh_renderer_component>(root, showing(slot)));
        REQUIRE(view.sample() > 2500.0f);
        REQUIRE(view.sample() < 3000.0f);
        publish_face(slot, large);
        REQUIRE(view.sample() > 5000.0f);
        slot.object.store(nullptr);
        slot.version.fetch_add(1);
        slot.state.store(assets::asset_state::UNLOADED);
        CHECK(view.sample() == 1000.0f);
    }

    TEST_CASE("scene_view_items - changing sprite size or its switch changes reach") {
        reach_fixture view = {};
        const auto root = view.add(0.0f);
        auto &world = view.editor.scene().world();
        CONJURE_REQUIRE_OK(world.add<renderer::sprite_component>(root, renderer::sprite_component{}));
        REQUIRE(view.sample() == 1000.0f);
        view.edit<renderer::sprite_component>(root).size.x = 8000.0f;
        REQUIRE(view.sample() > 4000.0f);
        const auto type = world.registry().id_of<renderer::sprite_component>();
        CONJURE_REQUIRE_OK(world.set_component_enabled(root, type, false));
        CHECK(view.sample() == 1000.0f);
    }

    TEST_CASE("scene_view_items - camera edits replace the kept frustum") {
        reach_fixture view = {};
        const auto root = view.add(-30.0f);
        CONJURE_REQUIRE_OK(view.editor.scene().world().add<renderer::camera_component>(root, {}));
        view.kept.collect(view.editor.context());
        REQUIRE(view.kept.shapes().size() == 1);
        REQUIRE(view.kept.shapes().front().farPlane != 734.0f);
        view.edit<renderer::camera_component>(root).cameraData.farPlane = 734.0f;
        view.kept.collect(view.editor.context());
        REQUIRE(view.kept.shapes().size() == 1);
        CHECK(view.kept.shapes().front().farPlane == 734.0f);
    }

    TEST_CASE("scene_view_items - light edits replace the kept sphere") {
        reach_fixture view = {};
        const auto root = view.add(-30.0f);
        CONJURE_REQUIRE_OK(view.editor.scene().world().add<renderer::light_component>(root, {}));
        view.kept.collect(view.editor.context());
        REQUIRE(view.kept.shapes().size() == 1);
        REQUIRE(view.kept.shapes().front().range != 24.0f);
        view.edit<renderer::light_component>(root).lightData.range = 24.0f;
        view.kept.collect(view.editor.context());
        REQUIRE(view.kept.shapes().size() == 1);
        CHECK(view.kept.shapes().front().range == 24.0f);
    }

    TEST_CASE("scene_view_items - emitter settings and visibility update kept travel") {
        reach_fixture view = {};
        const auto root = view.add(-1500.0f);
        renderer::particle_emitter_component emitter = {};
        emitter.speed = 150.0f;
        emitter.lifetime = 1.0f;
        CONJURE_REQUIRE_OK(view.editor.scene().world().add<renderer::particle_emitter_component>(root, emitter));
        REQUIRE(view.sample() < 2000.0f);
        view.edit<renderer::particle_emitter_component>(root).lifetime = 40.0f;
        REQUIRE(view.sample() > 5000.0f);
        CONJURE_REQUIRE_OK(view.editor.scene().set_enabled(root, false));
        CHECK(view.sample() < 1600.0f);
    }

    TEST_CASE("scene_view_items - the editor camera can move and turn without placing the scene again") {
        reach_fixture view = {};
        (void) view.add(-3000.0f);
        auto &context = view.editor.context();
        REQUIRE(view.sample() > 3000.0f);
        const auto before = context.world().version();
        CONJURE_CHECK_NO_ALLOCATIONS(view.kept.collect(context));
        auto &camera = context.camera();
        camera.set_look_at(math::vec3(0, 0, 10), math::vec3(0, 0, 20));
        CHECK(view.sample() == 1000.0f);
        camera.set_look_at(math::vec3(0, 0, 10), math::vec3(0));
        CHECK(view.sample() == doctest::Approx(3010.0f * 1.01f));
        camera.set_look_at(math::vec3(4000, 0, 10), math::vec3(4000, 0, 0));
        CHECK(view.sample() > 5000.0f);
        camera.set_orthographic(true);
        CHECK(view.sample() == doctest::Approx(3010.0f * 1.01f));
        // A new placement opens a new ECS change interval. Refitting alone must not.
        CHECK(context.world().version() == before);
    }

    TEST_CASE("scene_view_items - reading a selected object between draws reuses its placement") {
        reach_fixture view = {};
        const auto root = view.add(-10.0f);
        auto &context = view.editor.context();
        auto &scene = view.editor.scene();
        CONJURE_REQUIRE_OK(scene.world().add<renderer::light_component>(root));
        scene::local_bounds bounds = {};
        bounds.box = math::aabb::from_center_extents(math::vec3(0.0f), math::vec3(1.0f));
        CONJURE_REQUIRE_OK(scene.world().add<scene::local_bounds>(root, bounds));
        const auto guid = scene.guid_of(root);
        REQUIRE(guid.has_value());
        context.debug_draw().gizmos = true;
        context.selection().set(std::array{*guid});
        context.selection().rebuild(scene);
        view.kept.collect(context, true, false, true, true);
        REQUIRE(view.kept.target().has_value());
        CHECK(view.kept.target()->entity == root);
        REQUIRE(view.kept.shapes().size() == 1);
        const auto before = context.world().version();

        // The selected object's label, identity, pose and bounds are read between panel draws.
        const auto selected = scene.find_guid(context.selection().primary());
        REQUIRE(selected == root);
        CHECK(scene.name_of(selected).view() == "Marker");
        CHECK(scene.guid_of(selected) == guid);
        CHECK(scene.local_transform_of(selected).has_value());
        CHECK(scene.world_bounds(selected).has_value());
        view.kept.collect(context, true, false, true, true);
        CHECK(context.world().version() == before);
        REQUIRE(view.kept.shapes().size() == 1);
        CHECK(view.kept.shapes().front().guid == *guid);
    }

    TEST_CASE("scene_view_items - kept overlays follow their owners and the requested collection") {
        reach_fixture view = {};
        const auto root = view.add(-10.0f);
        const auto other = view.add(-90.0f);
        auto &context = view.editor.context();
        auto &scene = view.editor.scene();
        CONJURE_REQUIRE_OK(scene.world().add<renderer::light_component>(root, {}));
        CONJURE_REQUIRE_OK(scene.world().add<renderer::light_component>(other, {}));
        view.kept.collect(context);
        REQUIRE(view.kept.shapes().size() == 2);
        REQUIRE(view.kept.shapes().front().position.z == -10.0f);
        REQUIRE(view.kept.targets().empty());
        context.camera().set_look_at(math::vec3(0, 0, -100), math::vec3(0));
        view.kept.collect(context);
        REQUIRE(view.kept.shapes().size() == 2);
        CHECK(view.kept.shapes().front().position.z == -90.0f);
        const auto guid = core::uuid(475, 7);
        CONJURE_REQUIRE_OK(scene.set_guid(other, guid));
        view.kept.collect(context);
        REQUIRE(view.kept.shapes().size() == 2);
        CHECK(view.kept.shapes().front().guid == guid);
        view.kept.collect(context, true, true);
        CHECK(view.kept.targets().size() == 2);
        context.debug_draw().icons = false;
        view.kept.collect(context, true, true);
        CHECK(view.kept.shapes().empty());
        CHECK(view.kept.icons().empty());
        CHECK(view.kept.targets().size() == 2);
    }

    TEST_CASE("scene_view_items - a volume is placed under its parents and keeps the values its handles edit") {
        reach_fixture view = {};
        const auto root = view.add(-10.0f);
        const auto cave = view.add(0.0f);
        auto &scene = view.editor.scene();
        CONJURE_REQUIRE_OK(scene.set_parent(cave, root, scene::reparent_mode::KEEP_LOCAL));
        scene::local_transform pose = {};
        pose.position = math::vec3(0.0f, 0.0f, -10.0f);
        pose.scale = math::vec3(2.0f, -3.0f, 1.0f);
        CONJURE_REQUIRE_OK(scene.set_local_transform(root, pose));
        renderer::post_process_volume_component data = {};
        data.size = math::vec3(4.0f, 2.0f, 6.0f);
        data.offset = math::vec3(1.0f, 2.0f, 0.5f);
        data.fadeDistance = 0.0f;
        CONJURE_REQUIRE_OK(scene.world().add<renderer::post_process_volume_component>(cave, data));
        const auto sample = [&] {
            view.kept.collect(view.editor.context());
            REQUIRE(view.kept.volumes().size() == 1);
            return view.kept.volumes().front();
        };
        auto volume = sample();
        CHECK(volume.entity == cave);
        CHECK(volume.guid == scene.guid_of(cave));
        CHECK(volume.active);
        CHECK_FALSE(volume.sphere);
        CHECK(volume.size == data.size);
        CHECK(volume.offset == data.offset);
        CONJURE_CHECK_APPROX(glm::abs(volume.scale), math::vec3(2.0f, 3.0f, 1.0f));
        CONJURE_CHECK_APPROX(volume.shape.centre, math::vec3(2.0f, -6.0f, -9.5f));
        // From the centre four metres along X, three along Y, and three along Z.
        CHECK(renderer::region_weight(volume.shape, volume.shape.centre + math::vec3(3.99f, 2.99f, 2.99f)) == 1.0f);
        CHECK(renderer::region_weight(volume.shape, volume.shape.centre + math::vec3(4.01f, 0.0f, 0.0f)) == 0.0f);
        CHECK(renderer::region_weight(volume.shape, volume.shape.centre + math::vec3(0.0f, 3.01f, 0.0f)) == 0.0f);
        CHECK(renderer::region_weight(volume.shape, volume.shape.centre + math::vec3(0.0f, 0.0f, 3.01f)) == 0.0f);

        // Every edit counts at the next collection, without a frame between them.
        view.edit<renderer::post_process_volume_component>(cave).offset.x = -1.0f;
        CONJURE_CHECK_APPROX(sample().shape.centre, math::vec3(-2.0f, -6.0f, -9.5f));
        pose.position.z = -20.0f;
        CONJURE_REQUIRE_OK(scene.set_local_transform(root, pose));
        CONJURE_CHECK_APPROX(sample().shape.centre, math::vec3(-2.0f, -6.0f, -19.5f));
        auto &edited = view.edit<renderer::post_process_volume_component>(cave);
        edited.shape = renderer::volume_shape::SPHERE;
        edited.radius = 1.5f;
        volume = sample();
        CHECK(volume.sphere);
        CHECK(volume.radius == 1.5f);
        CONJURE_CHECK_APPROX(volume.shape.radius, 4.5f);
        CONJURE_REQUIRE_OK(scene.world().remove<renderer::post_process_volume_component>(cave));
        view.kept.collect(view.editor.context());
        CHECK(view.kept.volumes().empty());
    }

    TEST_CASE("scene_view_items - a volume switched off, or on an inactive object, is still placed but not active") {
        editor_test::headless_editor editor = {};
        constexpr std::string_view VOLUME = "conjure.renderer.post_process_volume";
        const auto guid = editor.create_entity("Cave");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", VOLUME}}));
        scene_view_items items = {};
        const auto expect = [&](bool active, std::string_view icon = "view.bounds") {
            CAPTURE(active);
            items.collect(editor.context());
            REQUIRE(items.volumes().size() == 1);
            CHECK(items.volumes().front().active == active);
            REQUIRE(items.icons().size() == 1);
            CHECK(items.icons().front().name == icon);
            CHECK(items.icons().front().active == active);
        };
        expect(true);
        (void) editor.ok("component.set_enabled", core::json::object({
          {"entity", guid}, {"type", VOLUME}, {"enabled", false},
        }));
        expect(false);
        (void) editor.ok("component.set_enabled", core::json::object({
          {"entity", guid}, {"type", VOLUME}, {"enabled", true},
        }));
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", guid}, {"enabled", false}}));
        expect(false);
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", guid}, {"enabled", true}}));
        // Another component's own mark takes the icon's place, never the volume's.
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "light"}}));
        expect(true, "entity.light.point");
        editor.context().debug_draw().icons = false;
        items.collect(editor.context());
        CHECK(items.volumes().empty());
        CHECK(items.icons().empty());
    }

    TEST_CASE("scene_view_items - an unchanged volume is neither placed nor allocated again") {
        reach_fixture view = {};
        const auto cave = view.add(-10.0f);
        auto &context = view.editor.context();
        CONJURE_REQUIRE_OK(context.world().add<renderer::post_process_volume_component>(cave, {}));
        view.kept.collect(context);
        REQUIRE(view.kept.volumes().size() == 1);
        const auto before = context.world().version();
        CONJURE_CHECK_NO_ALLOCATIONS(view.kept.collect(context));
        CHECK(context.world().version() == before);
        CHECK(view.kept.volumes().size() == 1);
    }

    TEST_CASE("scene_view_items - seeded edits match a fresh fit after every step") {
        reach_fixture view = {};
        auto &context = view.editor.context();
        auto &scene = view.editor.scene();
        core::random::random_engine random(475);
        const auto anchor = view.add(-1800.0f);
        std::array<ecs::entity, 8> nodes = {};
        for (auto &node : nodes) {
            node = view.add(-900.0f);
            CONJURE_REQUIRE_OK(scene.world().add<renderer::sprite_component>(node, {}));
        }
        for (u32 step = 0; step < 256; ++step) {
            CAPTURE(step);
            auto &node = nodes[random() % nodes.size()];
            const auto distance = static_cast<f32>(random() % 9000);
            switch (random() % 8) {
                case 0:
                    view.place(node, -distance);
                    break;
                case 1:
                    view.place(anchor, -distance);
                    break;
                case 2:
                    CONJURE_REQUIRE_OK(scene.set_parent(node,
                      scene.tree().parent_of(node).is_null() ? anchor : ecs::NULL_ENTITY,
                      scene::reparent_mode::KEEP_LOCAL));
                    break;
                case 3:
                    view.edit<renderer::sprite_component>(node).size.x = distance;
                    break;
                case 4:
                    CONJURE_REQUIRE_OK(scene.destroy_now(node));
                    node = view.add(-distance);
                    CONJURE_REQUIRE_OK(scene.world().add<renderer::sprite_component>(node, {}));
                    break;
                case 5:
                    context.camera().set_look_at(math::vec3(distance, 0, 10), math::vec3(distance, 0, 0));
                    break;
                case 6:
                    context.debug_draw().bounds = !context.debug_draw().bounds;
                    break;
                default:
                    context.camera().set_orthographic(!context.camera().is_orthographic());
                    break;
            }
            const auto kept = view.sample();
            scene_view_items fresh = {};
            fresh.collect(context);
            CHECK(kept == context.camera().far_plane());
        }
    }

    TEST_CASE("scene_view_items - a raw sprite outside the hierarchy contributes to range and Bounds") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        auto &world = editor.scene().world();
        const auto raw = world.create_entity();
        CONJURE_REQUIRE_OK(raw);
        scene::local_transform local = {};
        local.position.z = -4000.0f;
        CONJURE_REQUIRE_OK(world.add<scene::local_transform>(raw.value(), local));
        CONJURE_REQUIRE_OK(world.add<renderer::sprite_component>(raw.value(), renderer::sprite_component{}));
        editor.pump(2);
        REQUIRE_FALSE(editor.scene().root_owner(raw.value()).has_value());
        context.camera().set_look_at(math::vec3(0.0f, 0.0f, 10.0f), math::vec3(0.0f));
        context.debug_draw().bounds = true;
        scene_view_items items = {};
        items.collect(context);
        CHECK(context.camera().far_plane() == doctest::Approx(4010.0f * 1.01f));
        struct raw_sink final : overlay_line_sink {
            bool line(const math::vec3 &, const math::vec3 &, overlay_mark) override {
                return true;
            }

            bool sees(const math::aabb &box) const override {
                return std::abs(box.center().z + 4000.0f) < 0.01f;
            }
        };
        raw_sink sink = {};
        CHECK(items.draw_bounds(context.selection(), sink).shapes == 1);
    }

    TEST_CASE("scene_view_items - nested scale and rotation fit the rendered tip and its Bounds in one walk") {
        editor_test::headless_editor editor = {};
        const auto tip = scene_view_scaled_tip(editor);
        auto &context = editor.context();
        auto &world = editor.scene().world();
        const auto matrix = CONJURE_REQUIRE_NOT_NULL(world.get<const scene::render_world_transform>(tip)).matrix;
        REQUIRE(matrix[3].z == doctest::Approx(-5000.0f));
        scene_view_items items = {};
        items.collect(context);
        // The far limit of a perspective view is a distance (02_renderer.md R22).
        const math::vec3 eye = context.camera().position();
        CHECK(context.camera().far_plane() == doctest::Approx(glm::distance(math::vec3(matrix[3]), eye) * 1.01f));

        const auto guid = editor.scene().guid_of(tip);
        REQUIRE(guid.has_value());
        (void) editor.ok("component.add", core::json::object({
          {"entity", guid->to_string()},
          {"type", "sprite"},
          {"value", core::json::object({{"size", core::json::array({40.0f, 4.0f})}})},
        }));
        math::vec3 extent(20.0f, 2.0f, 0.001f);
        SUBCASE("sprite fallback") {
            CHECK_FALSE(world.has<scene::local_bounds>(tip));
        }
        SUBCASE("authored local box") {
            extent = math::vec3(30.0f, 3.0f, 1.0f);
            scene::local_bounds bounds = {};
            bounds.box = math::aabb::from_center_extents(math::vec3(0.0f), extent);
            CONJURE_REQUIRE_OK(world.add<scene::local_bounds>(tip, bounds));
        }
        const auto expected = math::aabb::from_center_extents(math::vec3(0.0f), extent).transformed(matrix);
        context.debug_draw().bounds = true;
        items.collect(context);
        const auto reach = context.camera().far_plane();
        const math::vec3 corner(expected.max.x, expected.max.y, expected.min.z);
        CHECK(reach == doctest::Approx(glm::distance(corner, eye) * 1.01f));
        struct bounds_sink final : overlay_line_sink {
            math::aabb drawn = {};

            bool line(const math::vec3 &from, const math::vec3 &to, overlay_mark) override {
                drawn.expand(from);
                drawn.expand(to);
                return true;
            }

            bool sees(const math::aabb &) const override {
                return true;
            }
        };
        bounds_sink sink = {};
        CHECK(items.draw_bounds(context.selection(), sink).shapes == 1);
        CONJURE_CHECK_APPROX(sink.drawn.min, expected.min);
        CONJURE_CHECK_APPROX(sink.drawn.max, expected.max);
        context.camera().fit_far(0.0);
        screenshot_request request = {};
        request.camera = "editor";
        const auto shot = screenshot_view(context, request, {});
        CONJURE_REQUIRE_OK(shot);
        CHECK(shot.value().cameraData.farPlane == reach);
        CONJURE_REQUIRE_OK(editor.scene().destroy_now(tip));
        items.collect(context);
        CHECK(context.camera().far_plane() == 1000.0f);
    }

    TEST_CASE("scene_view_items - a perspective view's far reaches objects to the side, an orthographic one's their "
              "depth") {
        editor_test::headless_editor editor = {};
        const auto aside = editor.scene().create_entity(core::string_id("Aside"));
        CONJURE_REQUIRE_OK(aside);
        math::transform place = {};
        place.position = math::vec3(3000.0f, 0.0f, -4000.0f);
        CONJURE_REQUIRE_OK(editor.scene().set_local_transform(aside.value(), place));
        editor_camera &camera = editor.context().camera();
        camera.set_look_at(math::vec3(0.0f), math::vec3(0.0f, 0.0f, -1.0f));
        scene_view_items items = {};
        items.collect(editor.context());
        CHECK(camera.far_plane() == doctest::Approx(5000.0f * 1.01f));
        camera.set_orthographic(true);
        items.collect(editor.context());
        CHECK(camera.far_plane() == doctest::Approx(4000.0f * 1.01f));

        // Behind the camera it needs no reach at all.
        camera.set_orthographic(false);
        camera.set_look_at(math::vec3(0.0f), math::vec3(0.0f, 0.0f, 1.0f));
        items.collect(editor.context());
        CHECK(camera.far_plane() == 1000.0f);
    }

    TEST_CASE("scene_view_items - a particle emitter has a selectable mark and a frame at its origin") {
        editor_test::headless_editor editor = {};
        const auto guid = editor.create_entity("Fountain");
        auto &context = editor.context();
        auto &camera = context.camera();
        camera.set_look_at(math::vec3(0.0f, 0.0f, 10.0f), math::vec3(0.0f));
        const auto component = [&](std::string_view type) {
            (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", type}}));
        };
        component("particle_emitter");
        editor.pump(2);
        scene_view_items items = {};
        context.debug_draw().bounds = true;
        items.collect(context);
        REQUIRE(items.icons().size() == 1);
        const auto id = core::uuid::parse(guid).value();
        CHECK(items.icons().front().name == "entity.particles");
        CHECK(items.icons().front().active);
        struct frame_sink final : overlay_line_sink {
            bool line(const math::vec3 &, const math::vec3 &, overlay_mark) override {
                return true;
            }

            bool sees(const math::aabb &) const override {
                return true;
            }
        };
        frame_sink sink = {};
        CHECK(items.draw_bounds(context.selection(), sink).shapes == 1);
        items.project(camera.projection_matrix(1.0f) * camera.view_matrix(), true);
        CHECK(items.hit(math::vec2(0.5f), math::vec2(800.0f), 24.0f) == id);
        const auto clicks = gather_pick_candidates(editor.scene());
        REQUIRE(clicks.size() == 1);
        CHECK(clicks.front().guid == id);
        const auto boxes = gather_box_candidates(editor.scene());
        REQUIRE(boxes.size() == 1);
        CHECK(boxes.front().guid == id);
        CHECK_FALSE(boxes.front().drawn);

        (void) editor.ok("component.set_enabled", core::json::object({
          {"entity", guid}, {"type", "particle_emitter"}, {"enabled", false},
        }));
        items.collect(context);
        REQUIRE(items.icons().size() == 1);
        CHECK_FALSE(items.icons().front().active);
        component("camera");
        items.collect(context);
        REQUIRE(items.icons().size() == 1);
        CHECK(items.icons().front().name == "entity.camera");
    }

    TEST_CASE("scene_view_items - particle travel extends fitted Far and a hidden emitter misses a click") {
        editor_test::headless_editor editor = {};
        auto &camera = editor.context().camera();
        const auto owner = editor.scene().create_entity(core::string_id("Jet"));
        CONJURE_REQUIRE_OK(owner);
        math::transform place = {};
        place.position = math::vec3(3000.0f, 0.0f, -4000.0f);
        CONJURE_REQUIRE_OK(editor.scene().set_local_transform(owner.value(), place));
        renderer::particle_emitter_component spray = {};
        spray.speed = 50.0f;
        spray.speedVariation = 0.0f;
        spray.lifetime = 2.0f;
        spray.lifetimeVariation = 0.0f;
        spray.gravity = math::vec3(0.0f);
        spray.startSize = 1.0f;
        spray.endSize = 1.0f;
        CONJURE_REQUIRE_OK(editor.scene().world().add<renderer::particle_emitter_component>(owner.value(), spray));
        camera.set_look_at(math::vec3(0.0f), math::vec3(0.0f, 0.0f, -1.0f));
        fit_editor_view(editor.context());
        CHECK(camera.far_plane() == doctest::Approx(5101.0f * 1.01f));
        camera.set_look_at(math::vec3(0.0f), math::vec3(0.0f, 1.0f, 0.0f));
        fit_editor_view(editor.context());
        CHECK(camera.far_plane() == doctest::Approx(5101.0f * 1.01f));
        camera.set_look_at(math::vec3(0.0f), place.position);
        REQUIRE(editor.ok("view.pick").root()["hit"].as_bool());
        camera.set_planes(0.1f, 4999.9f);
        CHECK_FALSE(editor.ok("view.pick").root()["hit"].as_bool());
        CHECK(editor.ok("view.pick", core::json::object({
          {"origin", core::json::array({0, 0, 0})}, {"direction", core::json::array({3, 0, -4})},
        })).root()["hit"].as_bool());
        camera.set_planes(0.1f, 5001.0f);
        CHECK(editor.ok("view.pick").root()["hit"].as_bool());
    }

    TEST_CASE("scene_view_items - auto far counts enabled particle travel with a ten kilometre ceiling") {
        editor_test::headless_editor editor = {};
        const auto guid = editor.create_entity("Smoke");
        auto &context = editor.context();
        auto &camera = context.camera();
        camera.set_look_at(math::vec3(0.0f, 0.0f, 10.0f), math::vec3(0.0f));
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", guid}, {"position", core::json::array({0, 0, -1500})},
        }));
        auto &world = editor.scene().world();
        const auto owner = editor.scene().find_guid(core::uuid::parse(guid).value());
        renderer::particle_emitter_component spray = {};
        spray.speed = 10.0f;
        spray.speedVariation = 0.5f;
        spray.lifetime = 2.0f;
        spray.lifetimeVariation = 0.5f;
        spray.gravity = math::vec3(0.0f, -10.0f, 0.0f);
        spray.startSize = 0.5f;
        spray.endSize = 2.0f;
        CONJURE_REQUIRE_OK(world.add<renderer::particle_emitter_component>(owner, spray));
        scene_view_items items = {};
        items.collect(context, false);
        CHECK(camera.far_plane() == doctest::Approx((1510.0f + 45.0f + 45.0f + 2.0f) * 1.01f));
        CONJURE_REQUIRE_NOT_NULL(world.get<renderer::particle_emitter_component>(owner)).lifetime = 600.0f;
        items.collect(context);
        CHECK(camera.far_plane() == doctest::Approx(11510.0f * 1.01f));
        (void) editor.ok("component.set_enabled", core::json::object({
          {"entity", guid}, {"type", "particle_emitter"}, {"enabled", false},
        }));
        items.collect(context);
        CHECK(camera.far_plane() < 1530.0f);
        (void) editor.ok("component.set_enabled", core::json::object({
          {"entity", guid}, {"type", "particle_emitter"}, {"enabled", true},
        }));
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", guid}, {"enabled", false}}));
        items.collect(context);
        CHECK(camera.far_plane() < 1530.0f);
    }

    TEST_CASE("scene_view_items - the icon and shape share the first enabled source and dim together") {
        editor_test::headless_editor editor = {};
        const auto guid = editor.create_entity("Rig");
        const auto component = [&](std::string_view command, std::string_view type) {
            (void) editor.ok(command, core::json::object({{"entity", guid}, {"type", type}}));
        };
        const auto switch_source = [&](std::string_view type, bool enabled) {
            (void) editor.ok("component.set_enabled", core::json::object({
              {"entity", guid}, {"type", type}, {"enabled", enabled},
            }));
        };
        scene_view_items items = {};
        const auto expect = [&](std::string_view name, std::optional<object_shape_kind> kind, bool active) {
            CAPTURE(name);
            CAPTURE(active);
            items.collect(editor.context());
            REQUIRE(items.icons().size() == 1);
            const auto &icon = items.icons().front();
            CHECK(icon.name == name);
            CHECK(icon.active == active);
            if (!kind) {
                CHECK(items.shapes().empty());
                return;
            }
            REQUIRE(items.shapes().size() == 1);
            const auto &shape = items.shapes().front();
            CHECK(shape.kind == *kind);
            CHECK(shape.guid == icon.guid);
            CHECK(shape.active == active);
        };
        constexpr auto camera = object_shape_kind::FRUSTUM;
        constexpr auto light = object_shape_kind::SPHERE;
        component("component.add", "camera");
        switch_source("camera", false);
        expect("entity.camera", camera, false);
        switch_source("camera", true);
        component("component.add", "light");
#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
        constexpr std::string_view sound = "conjure.audio.audio_source";
        component("component.add", sound);
#endif
        expect("entity.light.point", light, true);
        switch_source("light", false);
        expect("entity.camera", camera, true);
        switch_source("camera", false);
#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
        expect("tile.sound", std::nullopt, true);
        switch_source(sound, false);
#endif
        expect("entity.light.point", light, false);

        // Both off and just the object off use the same dim state. The component order still applies.
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", guid}, {"enabled", false}}));
        expect("entity.light.point", light, false);
        switch_source("camera", true);
        expect("entity.camera", camera, false);
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", guid}, {"enabled", true}}));
        expect("entity.camera", camera, true);
#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
        component("component.remove", "light");
        component("component.remove", "camera");
        expect("tile.sound", std::nullopt, false);
        switch_source(sound, true);
        expect("tile.sound", std::nullopt, true);
#endif
    }

    TEST_CASE("scene_view_items - half metre marks shrink with depth and clicks follow their size") {
        editor_test::headless_editor editor = {};
        const auto guid = editor.create_entity("Camera");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "camera"}}));
        auto &context = editor.context();
        auto &camera = context.camera();
        auto &settings = context.user_settings();
        camera.set_vertical_fov(math::HALF_PI);
        scene_view_items items = {};
        items.collect(context);
        const auto project = [&](f32 distance, f32 interface = 1.0f) {
            camera.set_look_at(math::vec3(0.0f, 0.0f, distance), math::vec3(0.0f));
            const auto clip = camera.projection_matrix(1.0f) * camera.view_matrix();
            items.project(clip, true, false, {}, icon_scale_for(context, 800.0f, interface));
        };
        const auto hit = [&](f32 offset) {
            return items.hit(math::vec2(0.5f + offset / 800.0f, 0.5f), math::vec2(800.0f)).has_value();
        };
        settings.sceneIconSize = 300;
        project(100.0f);
        REQUIRE(items.marks().size() == 1);
        CHECK(items.marks().front().diameter == 72.0f);
        CHECK(hit(35.0f));
        CHECK_FALSE(hit(37.0f));
        settings.sameSizeIcons = false;
        project(1.0f);
        REQUIRE(items.marks().size() == 1);
        CHECK(items.marks().front().diameter == 64.0f);
        CHECK_FALSE(hit(33.0f));
        // The UI scale moves the largest size, and further down the smallest, but not the size in the world.
        project(1.0f, 2.0f);
        REQUIRE(items.marks().size() == 1);
        CHECK(items.marks().front().diameter == 128.0f);
        project(10.0f, 2.0f);
        REQUIRE(items.marks().size() == 1);
        CHECK(items.marks().front().diameter == 60.0f);
        project(10.0f);
        REQUIRE(items.marks().size() == 1);
        CHECK(items.marks().front().diameter == 60.0f);
        settings.sceneIconSize = 100;
        project(10.0f);
        REQUIRE(items.marks().size() == 1);
        CHECK(items.marks().front().diameter == 20.0f);
        CHECK(hit(9.0f));
        CHECK_FALSE(hit(11.0f));
        project(51.0f);
        CHECK(items.marks().empty());
        CHECK_FALSE(hit(0.0f));
        project(40.0f);
        CHECK(items.marks().size() == 1);
        project(40.0f, 2.0f);
        CHECK(items.marks().empty());
        settings.sameSizeIcons = true;
        context.debug_draw().icons = false;
        items.collect(context, true, false, true, true);
        const auto clip = camera.projection_matrix(1.0f) * camera.view_matrix();
        items.project(clip, false, false, {}, icon_scale_for(context, 800.0f));
        REQUIRE(items.placements().size() == 1);
        CHECK(items.marks().empty());
        CHECK_FALSE(hit(0.0f));
    }

    TEST_CASE("scene_view_items - #505 tiny rings at 200 percent stay out of clicks and selection boxes") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        context.user_settings().sameSizeIcons = false;
        context.user_settings().sceneIconSize = 100;
        auto &camera = context.camera();
        camera.set_vertical_fov(math::HALF_PI);
        camera.set_look_at(math::vec3(0.0f, 0.0f, 40.0f), math::vec3(0.0f));
        const auto add = [&](std::string_view type, f32 x, f32 z) {
            const auto guid = editor.create_entity("Mark");
            (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", type}}));
            (void) editor.ok("entity.set_transform", core::json::object({
              {"entity", guid}, {"position", core::json::array({x, 0.0f, z})},
            }));
            return guid;
        };
        (void) add("camera", 0.0f, 0.0f);
        (void) add("light", 0.0f, 0.0f);
        (void) add("particle_emitter", 0.0f, 0.0f);
#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
        (void) add("conjure.audio.audio_source", 0.0f, 0.0f);
#endif
        const auto nearMark = add("light", 5.0f, 30.0f);
        editor.pump(2);
        scene_view_items items = {};
        items.collect(context, true, false, true, true);
        const auto clip = camera.projection_matrix(1.0f) * camera.view_matrix();
        items.project(clip, true, false, {}, icon_scale_for(context, 800.0f, 2.0f));
#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
        REQUIRE(items.placements().size() == 5);
#else
        REQUIRE(items.placements().size() == 4);
#endif
        REQUIRE(items.marks().size() == 1);
        CHECK(items.marks().front().guid.to_string() == nearMark);
        CHECK(items.marks().front().diameter == doctest::Approx(20.0f));
        CHECK_FALSE(items.hit(math::vec2(0.5f), math::vec2(800.0f)).has_value());
        for (const auto &place : items.placements().subspan(1)) {
            CHECK(place.diameter == 8.0f);
        }
    }

    TEST_CASE("scene_view_items - a nested mark projects and picks at its rendered origin") {
        editor_test::headless_editor editor = {};
        const auto tip = scene_view_scaled_tip(editor);
        auto &context = editor.context();
        const auto guid = editor.scene().guid_of(tip);
        REQUIRE(guid.has_value());
        (void) editor.ok("component.add", core::json::object({{"entity", guid->to_string()}, {"type", "light"}}));
        editor.pump(2);
        const auto &world = editor.scene().world();
        const auto matrix = CONJURE_REQUIRE_NOT_NULL(world.get<scene::render_world_transform>(tip)).matrix;
        scene_view_items items = {};
        items.collect(context);
        REQUIRE(items.icons().size() == 1);
        CONJURE_CHECK_APPROX(items.icons().front().position, math::vec3(matrix[3]));
        const auto clipFromWorld = context.camera().projection_matrix(1.0f) * context.camera().view_matrix();
        items.project(clipFromWorld, true);
        REQUIRE(items.marks().size() == 1);
        const auto clip = clipFromWorld * matrix[3];
        const math::vec2 uv(0.5f + 0.5f * clip.x / clip.w, 0.5f - 0.5f * clip.y / clip.w);
        CONJURE_CHECK_APPROX(items.marks().front().uv, uv);
        CHECK(items.hit(uv, math::vec2(800.0f), 24.0f) == guid);
        context.camera().set_planes(0.1f, 4000.0f);
        items.project(context.camera().projection_matrix(1.0f) * context.camera().view_matrix(), true);
        CHECK(items.marks().empty());
        context.camera().set_planes(5100.0f, 6000.0f);
        items.project(context.camera().projection_matrix(1.0f) * context.camera().view_matrix(), true);
        CHECK(items.marks().empty());
    }

    TEST_CASE("scene_view_items - icons and Bounds end where the perspective picture does, however the camera turns") {
        editor_test::headless_editor editor = {};
        const auto add = [&editor](
          std::string_view name, const math::vec3 &position, std::string_view type, core::json::document value
        ) {
            const std::string guid = editor.create_entity(name);
            (void) editor.ok("component.add", core::json::object({
              {"entity", guid}, {"type", type}, {"value", std::move(value)},
            }));
            (void) editor.ok("entity.set_transform", core::json::object({
              {"entity", guid},
              {"position", core::json::array({position.x, position.y, position.z})},
              {"rotation", core::json::array({0.0f, 0.0f, 45.0f})},
            }));
            return guid;
        };
        // From the eye with Far 50: "Aside" is 40 ahead and 53 away, "Within" 40 ahead and 47 away.
        const math::vec3 aside(35.0f, 0.0f, -40.0f);
        const math::vec3 within(25.0f, 0.0f, -40.0f);
        (void) add("Aside", aside, "light", core::json::document::object());
        const std::string lamp = add("Within", within, "light", core::json::document::object());
        const auto square = [] {
            return core::json::object({{"size", core::json::array({20.0f, 20.0f})}});
        };
        // A square 20 wide reaches 14.1 from its middle, turned or not. The upright box around a turned one reaches 20.
        (void) add("Behind the limit", math::vec3(0.0f, 0.0f, -68.0f), "sprite", square());
        (void) add("Across the limit", math::vec3(0.0f, 0.0f, -60.0f), "sprite", square());
        editor.pump(2);
        auto &context = editor.context();
        editor_camera &camera = context.camera();
        const auto marks_of = [&context, &camera](scene_view_items &items) {
            items.collect(context);
            items.project(picture_clip_from_world(camera, 2.0f), true, false, view_range_of(camera));
            return items.marks().size();
        };
        struct bounds_sink final : overlay_line_sink {
            math::aabb drawn = {};

            bool line(const math::vec3 &from, const math::vec3 &to, overlay_mark) override {
                drawn.expand(from);
                drawn.expand(to);
                return true;
            }

            bool sees(const math::aabb &) const override {
                return true;
            }
        };
        context.debug_draw().bounds = true;
        scene_view_items items = {};
        for (const math::vec3 &target : {math::vec3(0.0f, 0.0f, -40.0f), aside, within}) {
            CAPTURE(target.x);
            camera.set_look_at(math::vec3(0.0f), target);
            camera.set_planes(0.1f, 50.0f);
            REQUIRE(marks_of(items) == 1);
            CHECK(items.icons()[items.marks().front().index].guid.to_string() == lamp);
            bounds_sink sink = {};
            // The box of the light in range, and that of the square across the limit, whole.
            CHECK(items.draw_bounds(context.selection(), sink, view_range_of(camera)).shapes == 2);
            CHECK(sink.drawn.min.z == doctest::Approx(-60.0f).epsilon(0.001));
            camera.set_planes(0.1f, 200.0f);
            CHECK(marks_of(items) == 2);
            bounds_sink all = {};
            CHECK(items.draw_bounds(context.selection(), all, view_range_of(camera)).shapes == 4);
        }
    }

    TEST_CASE("screenshot_view - a headless editor camera reaches distant objects without a panel") {
        editor_test::headless_editor editor = {};
        const auto guid = editor.create_entity("Far");
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", guid}, {"position", core::json::array({0, 0, -3100})},
        }));
        auto &context = editor.context();
        context.camera().set_look_at(math::vec3(0.0f, 0.0f, 10.0f), math::vec3(0.0f));
        screenshot_request request = {};
        request.camera = "editor";
        const auto shot = screenshot_view(context, request, {});
        CONJURE_REQUIRE_OK(shot);
        CHECK(shot.value().cameraData.farPlane > 3110.0f);
        const auto editorView = resolve_camera_view(context, "editor", {});
        CONJURE_REQUIRE_OK(editorView);
        CHECK(editorView.value().cameraData.farPlane == shot.value().cameraData.farPlane);
        context.camera().set_planes(0.2f, 500.0f);
        const auto fixed = screenshot_view(context, request, {});
        CONJURE_REQUIRE_OK(fixed);
        CHECK(fixed.value().cameraData.farPlane == 500.0f);
    }

    TEST_CASE("make_editor_camera_view - the view is the editor camera that picking and the gizmos use") {
        editor_camera camera = {};
        camera.set_look_at(math::vec3(6.0f, 4.0f, 8.0f), math::vec3(1.0f, 0.5f, 0.0f));
        camera.set_vertical_fov(0.9f);
        camera.set_planes(0.25f, 500.0f);
        const renderer::render_target_id target = renderer::render_target_id::from_u64(0x0000000200000003ull);

        const renderer::render_view perspective = make_editor_camera_view(camera, target, true);
        CHECK(perspective.target == target);
        CONJURE_CHECK_APPROX(perspective.viewFromWorld, camera.view_matrix());
        CONJURE_CHECK_APPROX(perspective.cameraPosition, camera.position());
        CHECK(perspective.cameraData.projection == renderer::projection_type::PERSPECTIVE);
        CHECK(has_flag(perspective.flags, renderer::view_flags::DRAW_DEBUG));
        CHECK_FALSE(has_flag(perspective.flags, renderer::view_flags::NO_POST_PROCESS));
        // Its local-light shadows come from its own layers' casters, and it draws them (code sweep W3-SA-L3).
        CHECK(has_flag(perspective.flags, renderer::view_flags::ISOLATED_SHADOWS));
        CHECK_FALSE(has_flag(perspective.flags, renderer::view_flags::SKIP_SHADOWS));
        CHECK(perspective.layerMask == 0xFFFFFFFFu);
        // The renderer builds its projection from cameraData and the target's aspect; it must be the matrix
        // editor_camera::screen_ray unprojects with, or a click would not hit what the picture shows.
        for (const f32 aspect : {1.0f, 16.0f / 9.0f, 0.5f}) {
            CAPTURE(aspect);
            CONJURE_CHECK_APPROX(
              renderer::clip_from_view(perspective.cameraData, aspect),
              camera.projection_matrix(aspect)
            );
        }

        camera.set_orthographic(true);
        camera.set_orthographic_height(12.0f);
        const renderer::render_view orthographic = make_editor_camera_view(camera, target, false);
        CHECK(orthographic.cameraData.projection == renderer::projection_type::ORTHOGRAPHIC);
        CHECK(has_flag(orthographic.flags, renderer::view_flags::NO_POST_PROCESS));
        CHECK(has_flag(orthographic.flags, renderer::view_flags::ISOLATED_SHADOWS));
        CHECK_FALSE(has_flag(orthographic.flags, renderer::view_flags::SKIP_SHADOWS));
        CONJURE_CHECK_APPROX(
          renderer::clip_from_view(orthographic.cameraData, 1.5f),
          camera.projection_matrix(1.5f)
        );
    }

    TEST_CASE("regression - real-window RW2: the Scene view asks for the panel grey, a scene camera keeps black") {
        // The Scene view's picture became opaque, which hid the grey the panel drew behind it; the grey is now the
        // view's background, so empty space in an "editor" screenshot stays grey while a game view stays black. The
        // Scene panel adds KEEP_COVERAGE_ALPHA to its own view (its themed backdrop and grid show there); the view
        // made here, which screenshots take, never has it.
        CHECK(SCENE_VIEW_BACKGROUND == core::rgba8{30, 31, 36, 255});
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        const renderer::render_target_id target = renderer::render_target_id::from_u64(0x0000000100000001ull);
        for (const bool twoD : {false, true}) {
            CAPTURE(twoD);
            (void) editor.ok("view.set_mode", core::json::object({{"mode", twoD ? "2d" : "3d"}}));
            CHECK(make_editor_camera_view(context.camera(), target, !twoD).background == SCENE_VIEW_BACKGROUND);
            const core::result<renderer::render_view> shot = resolve_camera_view(context, "editor", target);
            CONJURE_REQUIRE_OK(shot);
            CHECK(shot.value().background == SCENE_VIEW_BACKGROUND);
            CHECK_FALSE(has_flag(shot.value().flags, renderer::view_flags::KEEP_COVERAGE_ALPHA));
        }
        const std::string camera = add_camera(
          editor,
          "Main",
          core::json::object({{"isMain", true}}),
          math::vec3(0.0f, 0.0f, 4.0f)
        );
        editor.pump(2);
        const core::result<renderer::render_view> game = resolve_camera_view(context, "game", target);
        CONJURE_REQUIRE_OK(game);
        CHECK(game.value().background == core::rgba8{});
        const core::result<renderer::render_view> named = resolve_camera_view(context, camera, target);
        CONJURE_REQUIRE_OK(named);
        CHECK(named.value().background == core::rgba8{});
    }

    TEST_CASE("resolve_camera - looking up a named camera leaves the published pose unchanged") {
        editor_test::headless_editor editor = {};
        const auto side = add_camera(editor, "Side", core::json::object({{"isMain", false}}), math::vec3(2.0f));
        editor.pump(2);
        auto &world = editor.context().world();
        const auto before = world.version();
        world.bump_version();
        const auto camera = resolve_camera(editor.context(), side, {});
        CONJURE_REQUIRE_OK(camera);
        CHECK(camera.value().entity == entity_of(editor, side));
        using pose = scene::render_world_transform;
        CHECK(world.view<const pose>().changed<pose>(before).entity_count() == 0);
    }

    TEST_CASE("resolve_camera_view - editor, game and an entity name the view the engine would draw") {
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        const renderer::render_target_id target = renderer::render_target_id::from_u64(0x0000000100000001ull);

        // "editor" needs no scene camera and follows the view mode: 2D keeps authored colours.
        (void) editor.ok(
          "view.set_camera",
          core::json::object({
            {"position", core::json::array({0.0f, 0.0f, 10.0f})},
            {"target", core::json::array({0.0f, 0.0f, 0.0f})},
          })
        );
        const core::result<renderer::render_view> editorView = resolve_camera_view(context, "editor", target);
        CONJURE_REQUIRE_OK(editorView);
        CHECK(editorView.value().target == target);
        CONJURE_CHECK_APPROX(editorView.value().cameraPosition, math::vec3(0.0f, 0.0f, 10.0f));
        CHECK_FALSE(has_flag(editorView.value().flags, renderer::view_flags::NO_POST_PROCESS));
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        const core::result<renderer::render_view> flatView = resolve_camera_view(context, "editor", target);
        CONJURE_REQUIRE_OK(flatView);
        CHECK(has_flag(flatView.value().flags, renderer::view_flags::NO_POST_PROCESS));
        CHECK(flatView.value().cameraData.projection == renderer::projection_type::ORTHOGRAPHIC);

        // No camera in the scene yet.
        CONJURE_CHECK_ERROR(resolve_camera_view(context, "game", target), protocol_error_code::COMPONENT_NOT_FOUND);

        // "game" is the camera the engine shows first: main cameras before the others, then by priority.
        const std::string side = add_camera(
          editor,
          "Side",
          core::json::object({{"isMain", false}, {"priority", 9}}),
          math::vec3(-7.0f, 0.0f, 0.0f)
        );
        editor.pump(2);
        core::result<renderer::render_view> game = resolve_camera_view(context, "game", target);
        CONJURE_REQUIRE_OK(game);
        CONJURE_CHECK_APPROX(game.value().cameraPosition, math::vec3(-7.0f, 0.0f, 0.0f));
        const std::string low = add_camera(
          editor,
          "MainLow",
          core::json::object({{"priority", 1}, {"postProcess", false}}),
          math::vec3(0.0f, 3.0f, 0.0f)
        );
        const std::string high = add_camera(
          editor,
          "MainHigh",
          core::json::object({{"priority", 5}}),
          math::vec3(0.0f, 0.0f, 4.0f)
        );
        editor.pump(2);
        game = resolve_camera_view(context, "game", target);
        CONJURE_REQUIRE_OK(game);
        CONJURE_CHECK_APPROX(game.value().cameraPosition, math::vec3(0.0f, 0.0f, 4.0f));
        CHECK(game.value().target == target);
        // A scene camera is drawn as the runtime presents it: with the debug lines the game draws (what the Game
        // panel shows and what renderer_subsystem gives every camera it presents).
        CHECK(has_flag(game.value().flags, renderer::view_flags::DRAW_DEBUG));
        CHECK_FALSE(has_flag(game.value().flags, renderer::view_flags::NO_POST_PROCESS));

        // An entity by guid is that entity's camera, with its own settings.
        const core::result<renderer::render_view> named = resolve_camera_view(context, low, target);
        CONJURE_REQUIRE_OK(named);
        CONJURE_CHECK_APPROX(named.value().cameraPosition, math::vec3(0.0f, 3.0f, 0.0f));
        CHECK(has_flag(named.value().flags, renderer::view_flags::NO_POST_PROCESS));
        CHECK(has_flag(named.value().flags, renderer::view_flags::DRAW_DEBUG));
        const core::result<renderer::render_view> sideView = resolve_camera_view(context, side, target);
        CONJURE_REQUIRE_OK(sideView);
        CONJURE_CHECK_APPROX(sideView.value().cameraPosition, math::vec3(-7.0f, 0.0f, 0.0f));
        CHECK_FALSE(high.empty());

        const std::string plain = editor.create_entity("Plain");
        CONJURE_CHECK_ERROR(resolve_camera_view(context, plain, target), protocol_error_code::COMPONENT_NOT_FOUND);
        CONJURE_CHECK_ERROR(
          resolve_camera_view(context, core::uuid::generate().to_string(), target),
          protocol_error_code::ENTITY_NOT_FOUND
        );
    }

    TEST_CASE("apply_debug_view - ambient occlusion sets debugMode and SKIP_SHADOWS, lit leaves the view as it was") {
        editor_camera camera = {};
        const renderer::render_target_id target = renderer::render_target_id::from_u64(0x0000000100000001ull);
        for (const bool postProcess : {true, false}) {
            CAPTURE(postProcess);
            const renderer::render_view original = make_editor_camera_view(camera, target, postProcess);
            renderer::render_view lit = original;
            apply_debug_view(lit, editor_context::shading_mode::LIT);
            check_same_settings(lit, original);
            CHECK(lit.debugMode == renderer::view_debug_mode::NONE);

            renderer::render_view occlusion = original;
            apply_debug_view(occlusion, editor_context::shading_mode::AMBIENT_OCCLUSION);
            CHECK(occlusion.debugMode == renderer::view_debug_mode::AMBIENT_OCCLUSION);
            CHECK(occlusion.flags == (original.flags | renderer::view_flags::SKIP_SHADOWS));
            // Nothing else changes: the camera, the target and the settings stay the view's.
            CHECK(occlusion.target == original.target);
            CONJURE_CHECK_APPROX(occlusion.viewFromWorld, original.viewFromWorld);
            CHECK(occlusion.settingsOverride == original.settingsOverride);
            CHECK(occlusion.background == original.background);
            // Applying it twice is the same as once.
            renderer::render_view twice = occlusion;
            apply_debug_view(twice, editor_context::shading_mode::AMBIENT_OCCLUSION);
            check_same_settings(twice, occlusion);
        }
    }

    TEST_CASE(
      "resolve_camera_view - game and a guid carry the camera's post_process override, the editor camera none"
    ) {
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        const renderer::render_target_id target = renderer::render_target_id::from_u64(0x0000000100000001ull);
        const std::string main = add_camera(
          editor,
          "Main",
          core::json::object({{"isMain", true}, {"priority", 2}}),
          math::vec3(0.0f, 1.0f, 5.0f)
        );
        add_overrides(editor, main);
        const std::string bare = add_camera(
          editor,
          "Bare",
          core::json::object({{"isMain", false}}),
          math::vec3(3.0f, 0.0f, 0.0f)
        );
        editor.pump(2);

        for (const std::string_view camera : {std::string_view("game"), std::string_view(main)}) {
            CAPTURE(camera);
            const core::result<renderer::render_view> view = resolve_camera_view(context, camera, target);
            CONJURE_REQUIRE_OK(view);
            CHECK(view.value().settingsOverride ==
              (renderer::view_settings_override_flags::POST_PROCESS | renderer::view_settings_override_flags::SSAO));
            CHECK(static_cast<f64>(view.value().postProcess.bloomIntensity) == doctest::Approx(0.3));
            CHECK(view.value().postProcess.tonemap == renderer::tonemap_operator::AGX);
            CHECK(static_cast<f64>(view.value().ssao.radius) == doctest::Approx(2.5));
            // The view the runtime's extraction builds for the same camera, field by field.
            check_same_settings(view.value(), extracted_view(editor, main, target));
        }
        // A camera without a post_process component overrides nothing.
        const core::result<renderer::render_view> plain = resolve_camera_view(context, bare, target);
        CONJURE_REQUIRE_OK(plain);
        CHECK(plain.value().settingsOverride == renderer::view_settings_override_flags::NONE);
        check_same_settings(plain.value(), extracted_view(editor, bare, target));
        // The Scene panel never applies a game camera's override.
        const core::result<renderer::render_view> editorView = resolve_camera_view(context, "editor", target);
        CONJURE_REQUIRE_OK(editorView);
        CHECK(editorView.value().settingsOverride == renderer::view_settings_override_flags::NONE);
        CHECK(editorView.value().postProcess == renderer::post_process_settings{});
    }

    TEST_CASE(
      "resolve_camera_view - the editor camera's local-light shadows are isolated, a scene camera's are shared with "
      "the game's views"
    ) {
        // Code sweep W3-SA-L3: the editor camera renders every layer, so its view must not widen the caster union the
        // scene cameras' views share, or the Game panel and a "game" capture would show local-light shadows of casters
        // on layers the game camera does not render.
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        const renderer::render_target_id target = renderer::render_target_id::from_u64(0x0000000100000001ull);
        for (const std::string_view mode : {std::string_view("3d"), std::string_view("2d")}) {
            CAPTURE(mode);
            (void) editor.ok("view.set_mode", core::json::object({{"mode", mode}}));
            const core::result<renderer::render_view> editorView = resolve_camera_view(context, "editor", target);
            CONJURE_REQUIRE_OK(editorView);
            CHECK(has_flag(editorView.value().flags, renderer::view_flags::ISOLATED_SHADOWS));
            CHECK(has_flag(editorView.value().flags, renderer::view_flags::DRAW_DEBUG));
            CHECK_FALSE(has_flag(editorView.value().flags, renderer::view_flags::SKIP_SHADOWS));
            CHECK(editorView.value().layerMask == 0xFFFFFFFFu);
        }

        const std::string main = add_camera(
          editor,
          "Main",
          core::json::object({{"isMain", true}, {"layerMask", 1}}),
          math::vec3(0.0f, 0.0f, 4.0f)
        );
        const std::string second = add_camera(
          editor,
          "Second",
          core::json::object({{"isMain", false}, {"layerMask", 3}}),
          math::vec3(-7.0f, 0.0f, 0.0f)
        );
        editor.pump(2);

        struct scene_camera_case {
            std::string_view camera = {};
            std::string_view guid = {};
            u32 layerMask = 0;
        };
        const std::array<scene_camera_case, 2> cases = {
          scene_camera_case{"game", main, 1u},
          scene_camera_case{second, second, 3u},
        };
        for (const scene_camera_case &entry : cases) {
            CAPTURE(entry.camera);
            const core::result<renderer::render_view> view = resolve_camera_view(context, entry.camera, target);
            CONJURE_REQUIRE_OK(view);
            CHECK_FALSE(has_flag(view.value().flags, renderer::view_flags::ISOLATED_SHADOWS));
            CHECK_FALSE(has_flag(view.value().flags, renderer::view_flags::SKIP_SHADOWS));
            CHECK(has_flag(view.value().flags, renderer::view_flags::DRAW_DEBUG));
            CHECK(view.value().layerMask == entry.layerMask);
            // The flags the runtime's extraction gives the same camera.
            CHECK(view.value().flags == extracted_view(editor, entry.guid, target).flags);
        }

        // resolve_camera's view is the one resolve_camera_view gives: the Scene view's camera frame and the Game
        // panel see the same flags.
        const core::result<resolved_camera> game = resolve_camera(context, "game", target);
        CONJURE_REQUIRE_OK(game);
        const core::result<renderer::render_view> gameView = resolve_camera_view(context, "game", target);
        CONJURE_REQUIRE_OK(gameView);
        CHECK(game.value().view.flags == gameView.value().flags);
        CHECK(game.value().entity == entity_of(editor, main));
    }

    TEST_CASE("screenshot_view - debugView ambient_occlusion gives debugMode AMBIENT_OCCLUSION and SKIP_SHADOWS for "
              "editor, game and a guid, and lit leaves the resolved view unchanged") {
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        const renderer::render_target_id target = renderer::render_target_id::from_u64(0x0000000100000001ull);
        screenshot_request request = {};
        request.camera = "game";
        CONJURE_CHECK_ERROR(screenshot_view(context, request, target), protocol_error_code::COMPONENT_NOT_FOUND);
        const std::string main = add_camera(
          editor,
          "Main",
          core::json::object({{"isMain", true}}),
          math::vec3(0.0f, 0.0f, 4.0f)
        );
        add_overrides(editor, main);
        editor.pump(2);
        // The Scene panel's own shading does not reach a screenshot.
        (void) editor.ok("view.set_debug_view", core::json::object({{"mode", "ambient_occlusion"}}));

        const std::array<std::string_view, 3> cameras = {"editor", "game", main};
        for (const std::string_view camera : cameras) {
            CAPTURE(camera);
            request.camera = std::string(camera);
            const core::result<renderer::render_view> resolvedView = resolve_camera_view(context, camera, target);
            CONJURE_REQUIRE_OK(resolvedView);

            request.debugView = "lit";
            const core::result<renderer::render_view> lit = screenshot_view(context, request, target);
            CONJURE_REQUIRE_OK(lit);
            check_same_settings(lit.value(), resolvedView.value());
            CHECK(lit.value().debugMode == renderer::view_debug_mode::NONE);
            CONJURE_CHECK_APPROX(lit.value().cameraPosition, resolvedView.value().cameraPosition);

            request.debugView = "ambient_occlusion";
            const core::result<renderer::render_view> occlusion = screenshot_view(context, request, target);
            CONJURE_REQUIRE_OK(occlusion);
            CHECK(occlusion.value().debugMode == renderer::view_debug_mode::AMBIENT_OCCLUSION);
            CHECK(occlusion.value().flags == (resolvedView.value().flags | renderer::view_flags::SKIP_SHADOWS));
            CHECK(occlusion.value().settingsOverride == resolvedView.value().settingsOverride);
            CHECK(occlusion.value().target == target);

            // A request parse_request would refuse cannot reach here; one built by hand reads as lit.
            request.debugView = "normals";
            const core::result<renderer::render_view> unknown = screenshot_view(context, request, target);
            CONJURE_REQUIRE_OK(unknown);
            check_same_settings(unknown.value(), resolvedView.value());
        }
    }

    TEST_CASE("screenshot_view - a game picture is framed to the project's aspect ratio, no other camera's is") {
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        const std::string main = add_camera(
          editor,
          "Main",
          core::json::object({{"isMain", true}}),
          math::vec3(0.0f, 0.0f, 4.0f)
        );
        editor.pump(2);
        const auto view_of = [&](std::string_view camera, u32 width, u32 height) {
            screenshot_request request = {};
            request.camera = std::string(camera);
            request.width = width;
            request.height = height;
            const core::result<renderer::render_view> view = screenshot_view(context, request, {});
            CONJURE_REQUIRE_OK(view);
            return view.value();
        };
        const auto clears = [](const renderer::render_view &view) {
            return has_flag(view.flags, renderer::view_flags::CLEAR_TARGET);
        };
        CHECK(view_of("game", 1280, 720).viewport.is_empty());
        CHECK_FALSE(clears(view_of("game", 1280, 720)));

        const core::json::document ratio = core::json::object({{"aspect_ratio", "4:3"}});
        (void) editor.ok(
          "project.set_settings",
          core::json::object({{"settings", core::json::object({{"window", ratio}})}})
        );
        CHECK(view_of("game", 1280, 720).viewport == math::urect{160, 0, 960, 720});
        CHECK(clears(view_of("game", 1280, 720)));
        CHECK(view_of("game", 800, 600).viewport.is_empty());
        CHECK_FALSE(clears(view_of("game", 800, 600)));
        for (const std::string_view other : {std::string_view("editor"), std::string_view(main)}) {
            CAPTURE(other);
            CHECK(view_of(other, 1280, 720).viewport.is_empty());
            CHECK_FALSE(clears(view_of(other, 1280, 720)));
        }
    }

    TEST_CASE("editor_context - without a Game panel the game's screen is the window framed to the project's ratio") {
        editor_test::headless_editor editor = {};
        engine::application &app = editor.context().engine();
        editor.pump();
        const engine::game_screen whole = app.current_game_screen();
        CHECK_FALSE(whole.framed);
        REQUIRE(whole.pixels.x > whole.pixels.y);
        const auto set_ratio = [&editor](std::string_view text) {
            const core::json::document window = core::json::object({{"aspect_ratio", text}});
            (void) editor.ok(
              "project.set_settings",
              core::json::object({{"settings", core::json::object({{"window", window}})}})
            );
            editor.pump();
        };
        set_ratio("1:1");
        CHECK(app.current_game_screen().framed);
        CHECK(app.current_game_screen().pixels == math::uvec2(whole.pixels.y));
        CHECK(app.current_game_screen() == engine::framed_screen(whole, engine::aspect_ratio{1, 1}));
        set_ratio("fill");
        CHECK(app.current_game_screen() == whole);
    }

    TEST_CASE("resolve_camera - the view with the entity it chose, none for the editor camera, errors as the view's") {
        // The Scene view's camera frame names the game camera by its entity (the mockup's "Camera, orthographic 10
        // units"), so resolve_camera tells which entity "game" chose; resolve_camera_view is its view alone.
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        const renderer::render_target_id target = renderer::render_target_id::from_u64(0x0000000100000001ull);
        const core::result<resolved_camera> editorCamera = resolve_camera(context, "editor", target);
        CONJURE_REQUIRE_OK(editorCamera);
        CHECK(editorCamera.value().entity == ecs::entity{});
        CONJURE_CHECK_ERROR(resolve_camera(context, "game", target), protocol_error_code::COMPONENT_NOT_FOUND);

        const std::string side = add_camera(
          editor,
          "Side",
          core::json::object({{"isMain", false}, {"priority", 9}}),
          math::vec3(-7.0f, 0.0f, 0.0f)
        );
        const std::string main = add_camera(editor, "Main", core::json::object({{"priority", 1}}), math::vec3(0.0f));
        editor.pump(2);
        // "game": the main camera, its view as resolve_camera_view gives it.
        const core::result<resolved_camera> game = resolve_camera(context, "game", target);
        CONJURE_REQUIRE_OK(game);
        CHECK(game.value().entity == entity_of(editor, main));
        const core::result<renderer::render_view> gameView = resolve_camera_view(context, "game", target);
        CONJURE_REQUIRE_OK(gameView);
        CONJURE_CHECK_APPROX(game.value().view.cameraPosition, gameView.value().cameraPosition);
        // A guid: that entity.
        const core::result<resolved_camera> named = resolve_camera(context, side, target);
        CONJURE_REQUIRE_OK(named);
        CHECK(named.value().entity == entity_of(editor, side));
        CONJURE_CHECK_APPROX(named.value().view.cameraPosition, math::vec3(-7.0f, 0.0f, 0.0f));
        CONJURE_CHECK_ERROR(
          resolve_camera(context, core::uuid::generate().to_string(), target),
          protocol_error_code::ENTITY_NOT_FOUND
        );
    }

    TEST_CASE("resolve_camera - game looks at the entities carrying a camera alone, whatever the scene's size") {
        // The Scene view resolves "game" every frame for its camera frame (3.16.10's budget): the choice visits the
        // cameras, never every entity, and still skips a disabled one.
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        const renderer::render_target_id target = renderer::render_target_id::from_u64(0x0000000100000001ull);
        (void) editor.ok("entity.create_many", core::json::object({{"count", 300}}));
        const std::string side = add_camera(
          editor,
          "Side",
          core::json::object({{"isMain", false}, {"priority", 9}}),
          math::vec3(-7.0f, 0.0f, 0.0f)
        );
        const std::string main = add_camera(editor, "Main", core::json::object({{"priority", 1}}), math::vec3(0.0f));
        const std::string off = add_camera(editor, "Off", core::json::object({{"priority", 50}}), math::vec3(3.0f));
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", off}, {"enabled", false}}));
        editor.pump(2);
        const core::result<resolved_camera> game = resolve_camera(context, "game", target);
        CONJURE_REQUIRE_OK(game);
        CHECK(game.value().entity == editor.scene().find_guid(core::uuid::parse(main).value()));
        CHECK(game.value().examined == 2);
        // As many with ten times the entities.
        (void) editor.ok("entity.create_many", core::json::object({{"count", 3000}}));
        editor.pump(1);
        const core::result<resolved_camera> again = resolve_camera(context, "game", target);
        CONJURE_REQUIRE_OK(again);
        CHECK(again.value().examined == 2);
        // The disabled camera turned on, the highest priority among the main ones: chosen.
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", off}, {"enabled", true}}));
        editor.pump(2);
        const core::result<resolved_camera> on = resolve_camera(context, "game", target);
        CONJURE_REQUIRE_OK(on);
        CHECK(on.value().entity == editor.scene().find_guid(core::uuid::parse(off).value()));
        CHECK(on.value().examined == 3);
        (void) side;
    }

    TEST_CASE("resolve_camera - game and its captures carry the same camera identity without changing pose timing") {
        editor_test::headless_editor editor = {};
        const auto main = add_camera(editor, "Main", core::json::object({{"isMain", true}}), math::vec3(1.0f));
        const auto side = add_camera(editor, "Side", core::json::object({{"isMain", false}}), math::vec3(2.0f));
        editor.pump(2);
        const auto game = resolve_camera_view(editor.context(), "game", {});
        CONJURE_REQUIRE_OK(game);
        CHECK(game.value().exposureCamera == entity_of(editor, main).to_u64());
        CHECK(game.value().poseCamera == 0);
        screenshot_request request = {};
        request.camera = side;
        const auto picture = screenshot_view(editor.context(), request, {});
        CONJURE_REQUIRE_OK(picture);
        CHECK(picture.value().exposureCamera == entity_of(editor, side).to_u64());
        CHECK(picture.value().poseCamera == picture.value().exposureCamera);
        request.camera = "game";
        const auto captured = screenshot_view(editor.context(), request, {});
        CONJURE_REQUIRE_OK(captured);
        CHECK(captured.value().exposureCamera == game.value().exposureCamera);
    }

    TEST_CASE("scene_panel_view - only lit 3D Scene and its capture opt into matching local game exposure") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "3d"}}));
        const auto main = add_camera(editor, "Main", core::json::object({{"isMain", true}}), math::vec3(3.0f));
        editor.pump(2);
        context.user_settings().matchGameExposure = true;
        screenshot_request request = {};
        const auto capture = [&](const std::string &name) {
            request.camera = name;
            const auto view = screenshot_view(context, request, {});
            CONJURE_REQUIRE_OK(view);
            return view.value();
        };
        const auto panel = [&] {
            return scene_panel_view(context, {}, editor_context::shading_mode::LIT);
        };
        CHECK(panel().matchGameExposure);
        CHECK(capture("editor").matchGameExposure);
        CHECK_FALSE(capture("game").matchGameExposure);
        CHECK_FALSE(capture(main).matchGameExposure);
        context.user_settings().matchGameExposure = false;
        CHECK_FALSE(panel().matchGameExposure);
        CHECK_FALSE(capture("editor").matchGameExposure);
        context.user_settings().matchGameExposure = true;
        request.debugView = "ambient_occlusion";
        CHECK_FALSE(capture("editor").matchGameExposure);
        request.debugView = "lit";
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        CHECK_FALSE(panel().matchGameExposure);
        CHECK_FALSE(capture("editor").matchGameExposure);
    }

    TEST_CASE("regression - #435 Scene and editor captures follow only the main camera's resolved exposure") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "3d"}}));
        auto &defaults = CONJURE_REQUIRE_NOT_NULL(context.engine_context().renderDefaults);
        auto project = defaults.get();
        project.postProcess.exposure = renderer::exposure_mode::MANUAL;
        project.postProcess.manualEv100 = 3.0f;
        project.postProcess.bloomIntensity = 0.25f;
        defaults.set(project);
        screenshot_request request = {};
        request.camera = "editor";
        request.debugView = "lit";
        const auto picture = [&] {
            const auto view = scene_panel_view(context, {}, context.current_shading_mode());
            const auto capture = screenshot_view(context, request, {});
            CONJURE_REQUIRE_OK(capture);
            check_same_settings(view, capture.value());
            return view;
        };
        constexpr auto INHERIT = renderer::view_settings_override_flags::NONE;
        CHECK(picture().settingsOverride == INHERIT);
        const auto side = add_camera(
          editor, "Side", core::json::object({{"isMain", false}, {"priority", 12}}), math::vec3(1.0f)
        );
        add_overrides(editor, side);
        const auto main = add_camera(editor, "Main", core::json::object({{"isMain", true}}), math::vec3(0.0f));
        editor.pump(2);
        // The main camera inherits the project, even though the other camera has an override.
        CHECK(picture().settingsOverride == INHERIT);
        add_overrides(editor, main);
        const auto mainEntity = entity_of(editor, main);
        const auto postId = context.components().find(core::string_id(renderer::POST_PROCESS_COMPONENT_TYPE_NAME));
        auto &post = CONJURE_REQUIRE_NOT_NULL(
          static_cast<renderer::post_process_component *>(context.world().get_raw(mainEntity, postId, true))
        );
        post.postProcess.exposure = renderer::exposure_mode::MANUAL;
        post.postProcess.manualEv100 = 8.0f;
        post.postProcess.exposureCompensation = 1.5f;
        post.postProcess.minEv100 = -4.0f;
        post.postProcess.maxEv100 = 12.0f;
        post.postProcess.adaptationSpeedUp = 6.0f;
        post.postProcess.adaptationSpeedDown = 4.0f;
        const auto manual = picture();
        CHECK(manual.settingsOverride == renderer::view_settings_override_flags::POST_PROCESS);
        CHECK(manual.postProcess.exposure == renderer::exposure_mode::MANUAL);
        CHECK(manual.postProcess.manualEv100 == 8.0f);
        CHECK(manual.postProcess.bloomIntensity == 0.25f);
        CHECK(manual.postProcess.tonemap == project.postProcess.tonemap);
        CHECK(manual.ssao == renderer::ssao_settings{});
        // No pump or camera reselection between these edits.
        post.postProcess.exposure = renderer::exposure_mode::AUTOMATIC;
        post.postProcess.manualEv100 = 9.0f;
        const auto automatic = picture();
        CHECK(automatic.postProcess.exposure == renderer::exposure_mode::AUTOMATIC);
        CHECK(automatic.postProcess.manualEv100 == 9.0f);
        CHECK(automatic.postProcess.exposureCompensation == 1.5f);
        CHECK(automatic.postProcess.minEv100 == -4.0f);
        CHECK(automatic.postProcess.maxEv100 == 12.0f);
        CHECK(automatic.postProcess.adaptationSpeedUp == 6.0f);
        CHECK(automatic.postProcess.adaptationSpeedDown == 4.0f);
        context.user_settings().matchGameExposure = false;
        CHECK(picture().settingsOverride == INHERIT);
        context.user_settings().matchGameExposure = true;
        (void) editor.ok("component.set", core::json::object({
          {"entity", main}, {"path", "camera.postProcess"}, {"value", false},
        }));
        // The game skips exposure and tonemapping now, so the Scene view does too, unless it keeps its own brightness.
        constexpr auto RAW = renderer::view_flags::NO_POST_PROCESS;
        const auto raw = picture();
        CHECK(raw.settingsOverride == INHERIT);
        CHECK(has_flag(raw.flags, RAW));
        context.user_settings().matchGameExposure = false;
        CHECK_FALSE(has_flag(picture().flags, RAW));
        context.user_settings().matchGameExposure = true;
        (void) editor.ok("view.set_debug_view", core::json::object({{"mode", "ambient_occlusion"}}));
        request.debugView = "ambient_occlusion";
        CHECK_FALSE(has_flag(picture().flags, RAW));
        request.debugView = "lit";
        (void) editor.ok("view.set_debug_view", core::json::object({{"mode", request.debugView}}));
        (void) editor.ok("history.undo");
        CHECK_FALSE(has_flag(picture().flags, RAW));
        const auto layer = editor.create_entity("Layer");
        (void) editor.ok("component.add", core::json::object({
          {"entity", layer}, {"type", "render_settings"},
          {"value", core::json::object({
             {"overridePostProcess", true}, {"postProcess", core::json::object({{"bloomIntensity", 0.75}})},
           })},
        }));
        const auto layered = picture();
        CHECK(layered.postProcess.exposureCompensation == 1.5f);
        CHECK(layered.postProcess.bloomIntensity == 0.75f);
        const auto diagnostic = editor.ok("render.resolved_settings");
        CHECK(diagnostic.root()["sources"]["postProcess"].as_string() == "scene");
        CHECK(diagnostic.root()["settings"]["postProcess"]["exposureCompensation"].as_f32() == 1.5f);
        CHECK(diagnostic.root()["settings"]["postProcess"]["bloomIntensity"].as_f32() == 0.75f);
        context.user_settings().matchGameExposure = false;
        const auto independent = editor.ok("render.resolved_settings");
        CHECK(independent.root()["settings"]["postProcess"]["exposureCompensation"].as_f32() == 0.0f);
        context.user_settings().matchGameExposure = true;
        request.debugView = "ambient_occlusion";
        (void) editor.ok("view.set_debug_view", core::json::object({{"mode", request.debugView}}));
        CHECK(picture().settingsOverride == INHERIT);
        request.debugView = "lit";
        (void) editor.ok("view.set_debug_view", core::json::object({{"mode", request.debugView}}));
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        CHECK(picture().settingsOverride == INHERIT);
    }

    TEST_CASE("game_camera - resolve_camera's game without an error, nothing allocated with a camera or without one") {
        // The Scene view asks for the game camera every frame (its camera frame): a scene without a camera is no
        // failure there, and resolve_camera's error for it built a message each frame.
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        const renderer::render_target_id target = renderer::render_target_id::from_u64(0x0000000100000001ull);
        // A first call may fill the per-type component id caches engine::find_main_camera reads
        // (component_registry::id_of) once, as the Scene view's first frame does.
        std::optional<resolved_camera> none = game_camera(context, target);
        CONJURE_CHECK_NO_ALLOCATIONS(none = game_camera(context, target));
        CHECK_FALSE(none.has_value());

        const std::string side = add_camera(
          editor,
          "Side",
          core::json::object({{"isMain", false}, {"priority", 9}}),
          math::vec3(-7.0f, 0.0f, 0.0f)
        );
        const std::string main = add_camera(editor, "Main", core::json::object({{"priority", 1}}), math::vec3(0.0f));
        // The chosen camera's post_process component is looked up too, still without an allocation.
        add_overrides(editor, main);
        editor.pump(2);
        std::optional<resolved_camera> chosen = game_camera(context, target);
        CONJURE_CHECK_NO_ALLOCATIONS(chosen = game_camera(context, target));
        REQUIRE(chosen.has_value());
        CHECK(chosen->view.settingsOverride ==
          (renderer::view_settings_override_flags::POST_PROCESS | renderer::view_settings_override_flags::SSAO));
        CHECK(static_cast<f64>(chosen->view.postProcess.bloomIntensity) == doctest::Approx(0.3));
        const core::result<resolved_camera> resolved = resolve_camera(context, "game", target);
        CONJURE_REQUIRE_OK(resolved);
        CHECK(chosen->entity == resolved.value().entity);
        CHECK(chosen->entity == editor.scene().find_guid(core::uuid::parse(main).value()));
        CHECK(chosen->view.target == target);
        CONJURE_CHECK_APPROX(chosen->view.cameraPosition, resolved.value().view.cameraPosition);
        CHECK(chosen->examined == 2);
        (void) side;
    }

    TEST_CASE("game_camera - none without a scene") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        editor_test::headless_editor editor(options);
        CHECK_FALSE(game_camera(editor.context(), renderer::render_target_id{}).has_value());
    }

    TEST_CASE("game_camera - names the camera engine::find_main_camera names") {
        // One main-camera rule: the Game panel, the Scene panel's camera frame and view.screenshot camera "game" show
        // the camera the shipped game shows first, with the count of candidates the engine's choice visited.
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        const renderer::render_target_id target = renderer::render_target_id::from_u64(0x0000000100000001ull);
        // The choice in both, the chosen camera's view as the runtime's extraction builds it.
        const auto check_follows_engine = [&](const std::string &expectedGuid, u32 expectedExamined) {
            CAPTURE(expectedGuid);
            u32 engineExamined = 0;
            const ecs::entity engineChoice = engine::find_main_camera(context.world(), engineExamined);
            const std::optional<resolved_camera> chosen = game_camera(context, target);
            REQUIRE(chosen.has_value());
            CHECK(chosen->entity == engineChoice);
            CHECK(chosen->entity == entity_of(editor, expectedGuid));
            CHECK(chosen->examined == engineExamined);
            CHECK(chosen->examined == expectedExamined);
            const renderer::render_view expected = extracted_view(editor, expectedGuid, target);
            CONJURE_CHECK_APPROX(chosen->view.cameraPosition, expected.cameraPosition);
            check_same_settings(chosen->view, expected);
        };

        // No camera, and a camera that is disabled: neither names one.
        CHECK(engine::find_main_camera(context.world()).is_null());
        CHECK_FALSE(game_camera(context, target).has_value());
        const std::string off = add_camera(editor, "Off", core::json::object({{"priority", 50}}), math::vec3(3.0f));
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", off}, {"enabled", false}}));
        editor.pump(2);
        CHECK(engine::find_main_camera(context.world()).is_null());
        CHECK_FALSE(game_camera(context, target).has_value());

        // A main camera before a camera of higher priority that is not main.
        const std::string side = add_camera(
          editor,
          "Side",
          core::json::object({{"isMain", false}, {"priority", 9}}),
          math::vec3(-7.0f, 0.0f, 0.0f)
        );
        const std::string main = add_camera(editor, "Main", core::json::object({{"priority", 1}}), math::vec3(0.0f));
        add_overrides(editor, main);
        editor.pump(2);
        check_follows_engine(main, 2);

        // A disabled main camera of the top priority changes nothing; enabled, it is the choice in both.
        const std::string top = add_camera(editor, "Top", core::json::object({{"priority", 100}}), math::vec3(5.0f));
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", top}, {"enabled", false}}));
        editor.pump(2);
        check_follows_engine(main, 2);
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", top}, {"enabled", true}}));
        editor.pump(2);
        check_follows_engine(top, 3);

        // The main cameras disabled: the camera that is not main.
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", top}, {"enabled", false}}));
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", main}, {"enabled", false}}));
        editor.pump(2);
        check_follows_engine(side, 1);
    }

    TEST_CASE("game_camera - two main cameras give the Game panel and the runtime the same picture [gpu]") {
        CONJURE_TEST_REQUIRE(
          CONJURE_PLATFORM_WINDOWS ? precondition::SOFTWARE_GPU_ADAPTER : precondition::SOFTWARE_VULKAN_ADAPTER
        );
        log_capture logs = {};
        constexpr u32 SIDE = 32;
        engine::application_desc desc = null_rendering_desc();
        desc.config.rendering.backend = CONJURE_PLATFORM_WINDOWS ? engine::rhi_backend_choice::D3D12
                                                                : engine::rhi_backend_choice::VULKAN;
        desc.config.rendering.preferSoftwareAdapter = true;
        desc.config.rendering.shaderDirectory = renderer_support::shader_directory();
        desc.config.rendering.offscreenWidth = SIDE;
        desc.config.rendering.offscreenHeight = SIDE;
        engine::application application(std::move(desc));
        CONJURE_REQUIRE_OK(application.initialise());
        {
            editor_context context(application, nullptr, editor_display_mode::HEADLESS_OFFSCREEN);
            // The panel must release its view before shutdown, and the context owns a module
            // consumer that shutdown calls. Keep that order even when a REQUIRE ends the case.
            struct shutdown_guard {
                engine::application &app;

                ~shutdown_guard() {
                    app.shutdown();
                }
            };
            const shutdown_guard shutdown{application};
            context.set_scene_state(true, {});
            renderer::renderer &instance = CONJURE_REQUIRE_NOT_NULL(context.renderer());
            ecs::world &world = context.world();

            // Each camera looks down -Z at its own solid sprite. Leave the two cameras in the same archetype
            // and change only their priorities so the red camera stays first in world order for the tie.
            const auto entity_at = [&world](f32 x, f32 z) {
                const core::result<ecs::entity> created = world.create_entity();
                CONJURE_REQUIRE_OK(created);
                scene::render_world_transform transform = {};
                transform.matrix = glm::translate(math::mat4(1.0f), math::vec3(x, 0.0f, z));
                CONJURE_REQUIRE_OK(world.add<scene::render_world_transform>(created.value(), transform));
                return created.value();
            };
            const auto camera_and_sprite = [&](f32 x, const math::vec4 &colour) {
                const ecs::entity eye = entity_at(x, 1.0f);
                renderer::camera_component camera = {};
                camera.isMain = true;
                camera.postProcess = false;
                CONJURE_REQUIRE_OK(world.add<renderer::camera_component>(eye, camera));
                renderer::sprite_component sprite = {};
                sprite.colour = colour;
                sprite.size = math::vec2(2.0f);
                CONJURE_REQUIRE_OK(world.add<renderer::sprite_component>(entity_at(x, 0.0f), sprite));
                return eye;
            };
            const ecs::entity red = camera_and_sprite(-4.0f, math::vec4(1.0f, 0.0f, 0.0f, 1.0f));
            const ecs::entity blue = camera_and_sprite(4.0f, math::vec4(0.0f, 0.0f, 1.0f, 1.0f));

            // As in game_panel and scene_picture, submit the resolved game view to its own UNORM target.
            // The runtime extracts its cameras independently into the off-screen target in that same frame.
            scene_view panel = {};
            CONJURE_REQUIRE_OK(panel.ensure(instance, math::uvec2(SIDE), rhi::texture_format::RGBA8_UNORM));
            const auto check_picture = [&](i32 redPriority, i32 bluePriority, core::rgba8 expected) {
                CAPTURE(redPriority);
                CAPTURE(bluePriority);
                CONJURE_REQUIRE_NOT_NULL(world.get<renderer::camera_component>(red)).priority = redPriority;
                CONJURE_REQUIRE_NOT_NULL(world.get<renderer::camera_component>(blue)).priority = bluePriority;
                const core::result<renderer::render_view> game = resolve_camera_view(context, "game", {});
                CONJURE_REQUIRE_OK(game);
                panel.submit(game.value());
                CONJURE_REQUIRE_OK(application.step_frame());

                const core::result<core::image> picture = instance.read_back(panel.target());
                CONJURE_REQUIRE_OK(picture);
                const core::result<core::image> runtime = application.read_back_offscreen();
                CONJURE_REQUIRE_OK(runtime);
                REQUIRE(picture.value().width() == SIDE);
                REQUIRE(picture.value().height() == SIDE);
                REQUIRE(runtime.value().width() == SIDE);
                REQUIRE(runtime.value().height() == SIDE);
                const core::rgba8 panelCentre = picture.value().pixel(SIDE / 2, SIDE / 2);
                const core::rgba8 runtimeCentre = runtime.value().pixel(SIDE / 2, SIDE / 2);
                CAPTURE(static_cast<i32>(panelCentre.r));
                CAPTURE(static_cast<i32>(panelCentre.b));
                CAPTURE(static_cast<i32>(runtimeCentre.r));
                CAPTURE(static_cast<i32>(runtimeCentre.b));
                CHECK(panelCentre == expected);
                CHECK(runtimeCentre == expected);
                CHECK(std::ranges::equal(picture.value().pixels(), runtime.value().pixels()));
            };
            check_picture(2, 1, core::rgba8{255, 0, 0, 255});
            check_picture(1, 2, core::rgba8{0, 0, 255, 255});
            check_picture(2, 2, core::rgba8{255, 0, 0, 255});
        }
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("game_camera - follows the switches of the camera and its post_process as the runtime does") {
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        const renderer::render_target_id target = renderer::render_target_id::from_u64(0x0000000100000001ull);
        const std::string next = add_camera(editor, "Next", core::json::object({{"priority", 1}}), math::vec3(2.0f));
        const std::string main = add_camera(editor, "Main", core::json::object({{"priority", 5}}), math::vec3(4.0f));
        add_overrides(editor, main);
        editor.pump(2);
        const ecs::component_registry &components = context.components();
        const auto enable = [&](std::string_view typeName, bool enabled) {
            const ecs::component_id id = components.find(core::string_id(typeName));
            CONJURE_REQUIRE_OK(context.world().set_component_enabled(entity_of(editor, main), id, enabled));
        };
        const auto check_shows = [&](const std::string &expectedGuid) {
            CAPTURE(expectedGuid);
            const std::optional<resolved_camera> chosen = game_camera(context, target);
            REQUIRE(chosen.has_value());
            CHECK(chosen->entity == entity_of(editor, expectedGuid));
            check_same_settings(chosen->view, extracted_view(editor, expectedGuid, target));
        };
        check_shows(main);

        // An off post_process leaves its camera the scene's settings, for the game camera and the named one.
        enable(renderer::POST_PROCESS_COMPONENT_TYPE_NAME, false);
        check_shows(main);
        const core::result<resolved_camera> plain = resolve_camera(context, main, target);
        CONJURE_REQUIRE_OK(plain);
        CHECK(plain.value().view.settingsOverride == renderer::view_settings_override_flags::NONE);
        enable(renderer::POST_PROCESS_COMPONENT_TYPE_NAME, true);
        check_shows(main);

        // An off camera leaves the game to the next one, but can still be looked through by name.
        enable(renderer::CAMERA_COMPONENT_TYPE_NAME, false);
        check_shows(next);
        const core::result<resolved_camera> named = resolve_camera(context, main, target);
        CONJURE_REQUIRE_OK(named);
        CONJURE_CHECK_APPROX(named.value().view.cameraPosition, math::vec3(4.0f));
        enable(renderer::CAMERA_COMPONENT_TYPE_NAME, true);
        check_shows(main);
    }

    TEST_CASE("resolve_camera_view - without a scene only the editor camera resolves") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        editor_test::headless_editor editor(options);
        const renderer::render_target_id target = renderer::render_target_id::from_u64(0x0000000100000001ull);
        CONJURE_CHECK_OK(resolve_camera_view(editor.context(), "editor", target));
        CONJURE_CHECK_ERROR(resolve_camera_view(editor.context(), "game", target), protocol_error_code::SCENE_NOT_OPEN);
    }

    TEST_CASE("scene_view - owns a render target through ensure, resize, submit and release") {
        log_capture logs = {};
        engine::application application(null_rendering_desc());
        CONJURE_REQUIRE_OK(application.initialise());
        renderer::renderer *instance = application.context().renderer;
        REQUIRE(instance != nullptr);
        {
            scene_view view = {};
            CHECK_FALSE(view.is_valid());
            CHECK(view.owner() == nullptr);
            CHECK_FALSE(view.colour_texture().is_valid());
            CHECK(view.frames_rendered() == 0);
            // Nothing to draw into: a submit is ignored.
            view.submit(renderer::render_view{});
            CHECK(instance->submitted_view_count() == 0);

            CONJURE_REQUIRE_OK(view.ensure(*instance, math::uvec2(320, 180)));
            REQUIRE(view.is_valid());
            CHECK(view.owner() == instance);
            CHECK(view.size() == math::uvec2(320, 180));
            const renderer::render_target_id target = view.target();
            const renderer::gpu_texture_id colour = view.colour_texture();
            CHECK(colour.is_valid());
            REQUIRE(instance->get_render_target(target) != nullptr);
            CHECK(instance->get_render_target(target)->size() == math::uvec2(320, 180));

            // The same size again does nothing; another size resizes in place, keeping the target and its
            // colour texture id, which is what keeps a registered ImGui texture valid.
            CONJURE_REQUIRE_OK(view.ensure(*instance, math::uvec2(320, 180)));
            CONJURE_REQUIRE_OK(view.ensure(*instance, math::uvec2(640, 400)));
            CHECK(view.target() == target);
            CHECK(view.colour_texture() == colour);
            CHECK(view.size() == math::uvec2(640, 400));
            CHECK(instance->get_render_target(target)->size() == math::uvec2(640, 400));
            // A zero side is clamped to one pixel instead of failing: a collapsed panel still has a picture.
            CONJURE_REQUIRE_OK(view.ensure(*instance, math::uvec2(0, 50)));
            CHECK(view.size() == math::uvec2(1, 50));

            // A submitted view is drawn into this view's target, whatever target it named.
            view.submit(make_editor_camera_view(editor_camera{}, renderer::render_target_id{}, true));
            CHECK(instance->submitted_view_count() == 1);
            CONJURE_REQUIRE_OK(application.step_frame());
            CHECK(instance->stats().viewsRendered == 1);
            CHECK(view.frames_rendered() == 1);

            // A target destroyed behind the view's back is made again.
            instance->destroy_render_target(target);
            CONJURE_REQUIRE_OK(view.ensure(*instance, math::uvec2(64, 64)));
            CHECK(view.is_valid());
            CHECK(view.size() == math::uvec2(64, 64));

            const renderer::render_target_id last = view.target();
            view.release();
            CHECK_FALSE(view.is_valid());
            CHECK(instance->get_render_target(last) == nullptr);

            // forget() lets go without destroying: for an owner that cannot know the renderer is alive.
            CONJURE_REQUIRE_OK(view.ensure(*instance, math::uvec2(32, 32)));
            const renderer::render_target_id kept = view.target();
            view.forget();
            CHECK_FALSE(view.is_valid());
            CHECK(view.owner() == nullptr);
            CHECK(instance->get_render_target(kept) != nullptr);
            instance->destroy_render_target(kept);

            // The destructor releases what is left.
            CONJURE_REQUIRE_OK(view.ensure(*instance, math::uvec2(16, 16)));
        }
        application.shutdown();
    }

    TEST_CASE("scene_view - ensure makes the target in the colour format asked for, and again when it changes") {
        // docs/design/19_ui_system.md 13.3: RGBA8_SRGB by default (the Scene panel), RGBA8_UNORM for a picture of what
        // the game shows (the Game panel, a screenshot). A resize keeps the format; another format is another target.
        log_capture logs = {};
        engine::application application(null_rendering_desc());
        CONJURE_REQUIRE_OK(application.initialise());
        renderer::renderer *instance = application.context().renderer;
        REQUIRE(instance != nullptr);
        const auto format_of = [instance](const scene_view &view) {
            const renderer::render_target *target = instance->get_render_target(view.target());
            REQUIRE(target != nullptr);
            return target->desc().colourFormat;
        };
        {
            scene_view view = {};
            CONJURE_REQUIRE_OK(view.ensure(*instance, math::uvec2(64, 32)));
            CHECK(format_of(view) == rhi::texture_format::RGBA8_SRGB);
            const renderer::render_target_id scene = view.target();

            // The same format at another size resizes in place.
            CONJURE_REQUIRE_OK(view.ensure(*instance, math::uvec2(96, 48), rhi::texture_format::RGBA8_SRGB));
            CHECK(view.target() == scene);
            CHECK(format_of(view) == rhi::texture_format::RGBA8_SRGB);

            // Another format: the old target is destroyed and a new one made, at the size asked for.
            CONJURE_REQUIRE_OK(view.ensure(*instance, math::uvec2(96, 48), rhi::texture_format::RGBA8_UNORM));
            REQUIRE(view.is_valid());
            CHECK(view.target() != scene);
            CHECK(instance->get_render_target(scene) == nullptr);
            CHECK(format_of(view) == rhi::texture_format::RGBA8_UNORM);
            CHECK(view.size() == math::uvec2(96, 48));
            CHECK(view.colour_texture().is_valid());
            const renderer::render_target_id game = view.target();

            // It stays while the format does, through a resize too.
            CONJURE_REQUIRE_OK(view.ensure(*instance, math::uvec2(96, 48), rhi::texture_format::RGBA8_UNORM));
            CONJURE_REQUIRE_OK(view.ensure(*instance, math::uvec2(128, 64), rhi::texture_format::RGBA8_UNORM));
            CHECK(view.target() == game);
            CHECK(format_of(view) == rhi::texture_format::RGBA8_UNORM);
            CHECK(view.size() == math::uvec2(128, 64));

            // A view drawn into the UNORM target goes through the blit, which encodes the scene into it.
            view.submit(make_editor_camera_view(editor_camera{}, renderer::render_target_id{}, true));
            CONJURE_REQUIRE_OK(application.step_frame());
            CHECK(instance->stats().viewsRendered == 1);
            CHECK(instance->stats().executed("tonemap"));
            CHECK(instance->stats().executed("blit"));

            // And back to the default.
            CONJURE_REQUIRE_OK(view.ensure(*instance, math::uvec2(128, 64)));
            CHECK(view.target() != game);
            CHECK(instance->get_render_target(game) == nullptr);
            CHECK(format_of(view) == rhi::texture_format::RGBA8_SRGB);
        }
        application.shutdown();
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - code sweep F104 a screenshot is captured only after a frame drew the camera's view") {
        log_capture logs = {};
        temp_directory directory("editor_scene_view_shot");
        engine::application application(null_rendering_desc());
        CONJURE_REQUIRE_OK(application.initialise());
        renderer::renderer *instance = application.context().renderer;
        REQUIRE(instance != nullptr);
        {
            // Declared after the application so it is destroyed first, as editor_application does it.
            editor_context context(application, nullptr, editor_display_mode::HEADLESS_OFFSCREEN);
            // On the null device the context installs no backend (there are no pixels); the backend itself
            // works there and reads back zeros, which is enough to follow its frames.
            CHECK_FALSE(context.screenshots().available());
            context.screenshots().set_backend(make_renderer_screenshot_backend(context, *instance));
            std::optional<protocol_response> answer = std::nullopt;
            const u32 client = context.events().register_client({});
            context.register_response_sink(client, [&answer](const protocol_response &response) {
                answer = response;
            });

            const std::filesystem::path path = directory.path() / "view.png";
            protocol_request request = {};
            request.id = make_id(1);
            request.command = "view.screenshot";
            request.args = core::json::object({
              {"path", path.generic_string()},
              {"width", 48},
              {"height", 32},
              {"waitFrames", 1},
            });
            request.clientId = client;
            CHECK_FALSE(context.dispatcher().dispatch(request).has_value());
            REQUIRE(context.screenshots().pending_count() == 1);
            // The request made the view known for the frame being built.
            CHECK(instance->submitted_view_count() == 1);

            // The tick of the same frame, before anything was rendered: the request used to be captured here,
            // an empty target. Now it waits, and the view is asked for again.
            context.tick();
            CHECK(context.screenshots().pending_count() == 1);
            CHECK_FALSE(answer.has_value());

            // Frame 1 draws it; waitFrames 1 asks for one more drawn frame before the capture.
            CONJURE_REQUIRE_OK(application.step_frame());
            CHECK(instance->stats().viewsRendered == 1);
            // Into a display-referred target, as the runtime's swapchain is: through the blit (docs/design/
            // 19_ui_system.md 13.3).
            REQUIRE(instance->stats().views.size() == 1);
            const renderer::render_target *shot = instance->get_render_target(instance->stats().views[0].target);
            REQUIRE(shot != nullptr);
            CHECK(shot->desc().colourFormat == rhi::texture_format::RGBA8_UNORM);
            CHECK(instance->stats().executed("blit"));
            context.tick();
            CHECK(context.screenshots().pending_count() == 1);
            CONJURE_REQUIRE_OK(application.step_frame());
            CHECK(instance->stats().viewsRendered == 1);
            context.tick();
            CHECK(context.screenshots().pending_count() == 0);
            // The PNG is written on a job-system worker: the wait is bounded by time, not by frames (code sweep FT2).
            const bool answered = editor_test::step_until(
              [&application, &context]() {
                  CONJURE_REQUIRE_OK(application.step_frame());
                  context.tick();
              },
              [&answer]() { return answer.has_value(); }
            );
            REQUIRE(answered);
            REQUIRE_MESSAGE(answer->ok, answer->errorMessage);
            CHECK(answer->result.root()["width"].as_i64() == 48);
            CHECK(answer->result.root()["height"].as_i64() == 32);
            CHECK(std::filesystem::is_regular_file(path));
            // The capture gave its target back, and nothing is queued for later frames.
            CONJURE_REQUIRE_OK(application.step_frame());
            CHECK(instance->stats().viewsRendered == 0);

            // A camera that does not exist fails when the request is made.
            answer.reset();
            request.id = make_id(2);
            request.args = core::json::object({{"path", path.generic_string()}, {"camera", "game"}});
            const std::optional<protocol_response> refused = context.dispatcher().dispatch(request);
            if (refused.has_value()) {
                answer = refused;
            }
            for (u32 frame = 0; frame < 10 && !answer.has_value(); ++frame) {
                context.tick();
                CONJURE_REQUIRE_OK(application.step_frame());
            }
            REQUIRE(answer.has_value());
            CHECK_FALSE(answer->ok);
            CHECK(context.screenshots().pending_count() == 0);

            // A request still waiting when the engine goes: cancelled, and the backend lets go of its target
            // without calling into a renderer that may no longer exist.
            answer.reset();
            request.id = make_id(3);
            request.args = core::json::object({{"path", path.generic_string()}, {"waitFrames", 1000}});
            CHECK_FALSE(context.dispatcher().dispatch(request).has_value());
            CHECK(context.screenshots().pending_count() == 1);
            context.unregister_response_sink(client);
            context.events().unregister_client(client);
            application.shutdown();
        }
    }

    TEST_CASE("regression - real-window RW2: view.screenshot is the opaque Scene view grey where nothing drew [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        temp_directory directory("editor_scene_view_opaque_shot");
        engine::application application(null_rendering_desc());
        CONJURE_REQUIRE_OK(application.initialise());
        // The editor's engine renders on the null device; the screenshot backend draws on a WARP renderer of its
        // own, which this case drives one frame at a time as the engine's frame loop would.
        renderer_support::headless_renderer gpu = renderer_support::make_headless_renderer(true);
        {
            // Declared after the application and the WARP renderer, so it and its backend go first.
            editor_context context(application, nullptr, editor_display_mode::HEADLESS_OFFSCREEN);
            context.screenshots().set_backend(make_renderer_screenshot_backend(context, *gpu));
            // The 3D editor camera is post-processed (automatic exposure, bloom, the tonemap curve); the 2D one
            // draws with NO_POST_PROCESS. Either way the PNG must be opaque.
            SUBCASE("the 3D view, post-processed") {
                context.set_view_mode(editor_context::view_mode::THREE_D);
            }
            SUBCASE("the 2D view, without post-processing") {
                context.set_view_mode(editor_context::view_mode::TWO_D);
            }
            const bool twoD = context.current_view_mode() == editor_context::view_mode::TWO_D;
            CAPTURE(twoD);
            std::optional<protocol_response> answer = std::nullopt;
            const u32 client = context.events().register_client({});
            context.register_response_sink(client, [&answer](const protocol_response &response) {
                answer = response;
            });

            const std::filesystem::path path = directory.path() / "empty.png";
            protocol_request request = {};
            request.id = make_id(1);
            request.command = "view.screenshot";
            request.args = core::json::object({
              {"path", path.generic_string()},
              {"camera", "editor"},
              {"width", 48},
              {"height", 32},
              {"waitFrames", 1},
            });
            request.clientId = client;
            CHECK_FALSE(context.dispatcher().dispatch(request).has_value());
            REQUIRE(context.screenshots().pending_count() == 1);
            // The capture waits for drawn frames and its PNG is written on a job-system worker: the wait is bounded
            // by time, not by frames (code sweep FT2).
            const bool answered = editor_test::step_until(
              [&gpu, &application, &context]() {
                  (void) gpu->begin_extract();
                  gpu->end_extract();
                  CONJURE_REQUIRE_OK(gpu->render_frame());
                  CONJURE_REQUIRE_OK(application.step_frame());
                  context.tick();
              },
              [&answer]() { return answer.has_value(); }
            );
            REQUIRE(answered);
            REQUIRE_MESSAGE(answer->ok, answer->errorMessage);

            const core::result<core::image> written = core::image::load_file(path);
            CONJURE_REQUIRE_OK(written);
            const core::image &image = written.value();
            REQUIRE(image.width() == 48);
            REQUIRE(image.height() == 32);
            // The scene is empty, so every pixel is "where nothing drew": the Scene view's grey, opaque. A screenshot
            // never keeps the coverage as alpha, as the Scene panel's own picture does.
            u32 otherPixels = 0;
            for (u32 y = 0; y < image.height(); ++y) {
                for (u32 x = 0; x < image.width(); ++x) {
                    otherPixels += image.pixel(x, y) != SCENE_VIEW_BACKGROUND ? 1u : 0u;
                }
            }
            const core::rgba8 centre = image.pixel(24, 16);
            CAPTURE(static_cast<i32>(centre.r));
            CAPTURE(static_cast<i32>(centre.g));
            CAPTURE(static_cast<i32>(centre.b));
            CAPTURE(static_cast<i32>(centre.a));
            CHECK(otherPixels == 0);
            CHECK(centre == SCENE_VIEW_BACKGROUND);
            context.unregister_response_sink(client);
            context.events().unregister_client(client);
            application.shutdown();
        }
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("view.screenshot - the first frame of a reopened scene uses its saved camera pose") {
        camera_picture picture = {};
        picture.move(picture.camera);
        (void) picture.editor.ok("scene.save");
        (void) picture.editor.ok("scene.new", core::json::object({{"name", "empty"}}));
        (void) picture.editor.ok("scene.open", core::json::object({{"path", "scenes/test"}}));
        picture.check_first_frame();
    }

    TEST_CASE("view.screenshot - component.set moves the camera for the very next picture") {
        camera_picture picture = {};
        picture.editor.pump();
        picture.move(picture.camera);
        picture.check_first_frame();
    }

    TEST_CASE("view.screenshot - a paused camera follows its moved parent in the first picture") {
        camera_picture picture = {};
        const auto dolly = picture.editor.create_entity("Dolly");
        (void) picture.editor.ok(
          "entity.set_parent", core::json::object({{"entity", picture.camera}, {"parent", dolly}})
        );
        (void) picture.editor.ok("play.start");
        picture.editor.pump();
        (void) picture.editor.ok("play.pause");
        picture.move(dolly);
        picture.check_first_frame();
    }

    TEST_CASE("view.screenshot - Play samples the camera between the body's two fixed poses") {
        camera_picture picture = {};
        (void) picture.editor.ok("play.start");
        picture.editor.pump();
        // The same endpoints physics writes. Neither endpoint nor the simulation transform sees the tile.
        scene::interpolated_transform poses = {};
        poses.previous.position = math::vec3(1950.0f, 0.0f, 5.0f);
        poses.current.position = math::vec3(2050.0f, 0.0f, 5.0f);
        const auto lens = entity_of(picture.editor, picture.camera);
        auto &context = picture.editor.context();
        CONJURE_REQUIRE_OK(context.world().add<scene::interpolated_transform>(lens, poses));
        picture.check_first_frame();
        CHECK(std::abs(context.engine().time().interpolationAlpha - 0.5f) < 0.001f);
        CHECK(approx_equal(extracted_view(picture.editor, picture.camera, {}).cameraPosition,
          math::vec3(2000.0f, 0.0f, 5.0f), 0.01f));
    }

    TEST_CASE("view.screenshot - game and named cameras lay out only the HUD shown at their own frame") {
        editor_test::headless_editor editor(editor_test::offscreen_options(editor_test::HUD_PROJECT_JSON));
        editor_test::add_hud(editor);
        auto &context = editor.context();
        auto &drawing = CONJURE_REQUIRE_NOT_NULL(context.renderer());
        const auto ratio = core::json::object({{"aspect_ratio", "4:3"}});
        (void) editor.ok(
          "project.set_settings",
          core::json::object({{"settings", core::json::object({{"window", ratio}})}})
        );
        const auto camera = add_camera(editor, "Main", core::json::object({{"isMain", true}}), math::vec3(0.0f));
        editor.pump(2);
        auto first = make_renderer_screenshot_backend(context, drawing);
        auto second = make_renderer_screenshot_backend(context, drawing);
        screenshot_request game = {};
        game.camera = "game";
        game.width = 128;
        game.height = 72;
        screenshot_request named = {};
        named.camera = camera;
        named.width = 80;
        named.height = 48;
        const auto check = [&](screenshot_backend &backend, const screenshot_request &request) {
            REQUIRE(backend.frame_rendered(request));
            const auto image = backend.capture(request);
            CONJURE_REQUIRE_OK(image);
            CHECK(image->width() == request.width);
            CHECK(image->height() == request.height);
        };

        CONJURE_REQUIRE_OK(first->begin(game));
        editor.pump();
        CHECK(drawing.stats().uiListsDrawn == 0);
        check(*first, game);
        (void) editor.ok("play.start");
        editor.pump(2);
        CONJURE_REQUIRE_OK(first->begin(game));
        editor.pump();
        CHECK(drawing.stats().uiListsDrawn == 0);
        REQUIRE(first->frame_rendered(game));
        first->prepare_frame(game);
        CONJURE_REQUIRE_OK(second->begin(named));
        const auto views = drawing.submitted_views();
        REQUIRE(views.size() == 2);
        CHECK(views[0].viewport == math::urect{16, 0, 96, 72});
        CHECK(views[1].viewport.is_empty());
        CHECK(views[0].target != views[1].target);
        const auto surface = context.engine().current_game_ui_surface();
        editor_test::show_hud(editor);
        editor.pump();
        CHECK(drawing.stats().uiListsDrawn == 2);
        CHECK(drawing.stats().uiListsRefused == 0);
        check(*first, game);
        check(*second, named);
        CHECK(context.engine().current_game_ui_surface() == surface);

        (void) editor.ok("play.pause");
        game.gameUi = false;
        CONJURE_REQUIRE_OK(first->begin(game));
        CONJURE_REQUIRE_OK(second->begin(named));
        editor.pump();
        CHECK(drawing.stats().uiListsDrawn == 1);
        check(*first, game);
        check(*second, named);
        named.camera = "editor";
        CONJURE_REQUIRE_OK(second->begin(named));
        editor.pump();
        CHECK(drawing.stats().uiListsDrawn == 0);
        check(*second, named);
        editor.pump();
        CHECK(context.engine().current_game_ui_surface() == surface);
        CHECK_FALSE(context.engine().game_ui_has_list());
        (void) editor.ok("play.stop");
    }

    TEST_CASE("view.screenshot - only the capture frame draws the HUD even when a camera comes back") {
        editor_test::headless_editor editor(editor_test::offscreen_options(editor_test::HUD_PROJECT_JSON));
        editor_test::add_hud(editor);
        auto &context = editor.context();
        auto &drawing = CONJURE_REQUIRE_NOT_NULL(context.renderer());
        context.screenshots().set_backend(make_renderer_screenshot_backend(context, drawing));
        const auto camera = add_camera(editor, "Main", core::json::object({{"isMain", true}}), math::vec3(0.0f));
        (void) editor.ok("play.start");
        editor_test::show_hud(editor);
        editor.pump(2);
        const auto enable = [&](bool enabled) {
            (void) editor.ok("component.set_enabled", core::json::object({
              {"entity", camera}, {"type", "camera"}, {"enabled", enabled}
            }));
        };
        // The last request also checks that a missing tick is not carried into the next wait.
        for (bool interrupted : {false, true, false}) {
            editor_test::parked_client client(editor);
            const auto args = core::json::object({
              {"camera", "game"}, {"path", "wait.png"}, {"width", 64}, {"height", 64}, {"waitFrames", 2}
            });
            REQUIRE_FALSE(client.dispatch("view.screenshot", args).has_value());
            editor.pump();
            CHECK(drawing.stats().uiListsDrawn == 0);
            // A named camera can still be inspected while off. Only the game resolver loses this view.
            if (interrupted) {
                enable(false);
                REQUIRE_FALSE(game_camera(context, {}).has_value());
            }
            editor.pump();
            CHECK(drawing.stats().uiListsDrawn == 0);
            if (interrupted) {
                enable(true);
                REQUIRE(game_camera(context, {}).has_value());
            }
            editor.pump();
            CHECK(drawing.stats().uiListsDrawn == 1);
            CHECK(drawing.stats().uiListsRefused == 0);
            REQUIRE(client.wait().ok);
        }
        (void) editor.ok("play.stop");
    }

    TEST_CASE("view.screenshot - ambient occlusion stays free of the HUD on game and entity cameras") {
        editor_test::headless_editor editor(editor_test::offscreen_options(editor_test::HUD_PROJECT_JSON));
        editor_test::add_hud(editor);
        auto &context = editor.context();
        auto &drawing = CONJURE_REQUIRE_NOT_NULL(context.renderer());
        const auto camera = add_camera(editor, "Main", core::json::object({{"isMain", true}}), math::vec3(0.0f));
        (void) editor.ok("play.start");
        editor_test::show_hud(editor);
        editor.pump(2);
        auto backend = make_renderer_screenshot_backend(context, drawing);
        screenshot_request request = {};
        request.width = 64;
        request.height = 64;
        for (const auto &name : {std::string("game"), camera}) {
            request.camera = name;
            request.debugView = "lit";
            CONJURE_REQUIRE_OK(backend->begin(request));
            editor.pump();
            CHECK(drawing.stats().uiListsDrawn == 1);
            CONJURE_REQUIRE_OK(backend->capture(request));
            request.debugView = "ambient_occlusion";
            CONJURE_REQUIRE_OK(backend->begin(request));
            editor.pump();
            CHECK(drawing.stats().uiListsDrawn == 0);
            CHECK(drawing.stats().uiListsRefused == 0);
            CONJURE_REQUIRE_OK(backend->capture(request));
        }
        (void) editor.ok("play.stop");
    }

    TEST_CASE("view.screenshot - scene alone needs a camera even with a live menu") {
        editor_test::headless_editor editor(editor_test::offscreen_options(editor_test::HUD_PROJECT_JSON));
        editor_test::add_hud(editor);
        auto &context = editor.context();
        auto &drawing = CONJURE_REQUIRE_NOT_NULL(context.renderer());
        context.screenshots().set_backend(make_renderer_screenshot_backend(context, drawing));
        (void) editor.ok("play.start");
        editor_test::show_hud(editor);
        editor.pump(2);
        const auto args = core::json::object({{"camera", "game"}, {"path", "menu.png"}, {"gameUi", false}});
        CHECK(editor.fail("view.screenshot", args) == protocol_error_code::COMPONENT_NOT_FOUND);
        CHECK(context.engine().current_game_ui_surface().pictureTarget == 0);
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "menu.png"));
        (void) editor.ok("play.stop");
    }

    TEST_CASE("view.screenshot - a Play camera lost during a wait frees the queue at Stop") {
        editor_test::headless_editor editor(editor_test::offscreen_options(editor_test::HUD_PROJECT_JSON));
        editor_test::add_hud(editor);
        auto &context = editor.context();
        auto &drawing = CONJURE_REQUIRE_NOT_NULL(context.renderer());
        context.screenshots().set_backend(make_renderer_screenshot_backend(context, drawing));
        (void) editor.ok("play.start");
        editor_test::show_hud(editor);
        const auto camera = add_camera(editor, "Temporary", core::json::object({{"isMain", true}}), math::vec3(0.0f));
        editor.pump(2);
        editor_test::parked_client client(editor);
        const auto args = core::json::object({
          {"camera", camera}, {"path", "gone.png"}, {"width", 64}, {"height", 64}, {"waitFrames", 5}
        });
        REQUIRE_FALSE(client.dispatch("view.screenshot", args).has_value());
        editor.pump();
        REQUIRE(drawing.stats().uiListsDrawn == 0);
        (void) editor.ok("play.stop");
        const auto stopped = client.wait();
        CHECK_FALSE(stopped.ok);
        CHECK(stopped.errorCode == protocol_error_code::STALE_STATE);
        CHECK(stopped.errorMessage.find("camera") != std::string::npos);
        CHECK(stopped.errorMessage.find("removed or switched off") != std::string::npos);
        CHECK(stopped.errorMessage.find(camera) != std::string::npos);
        CHECK(context.screenshots().pending_count() == 0);
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "gone.png"));
    }

    TEST_CASE("view.screenshot - a game with no camera is its game UI alone, at the game UI surface's size") {
        // docs/design/19_ui_system.md 13.18: without a Game panel the GAME surface is the window's, so the backend
        // names a target of its own as the game picture until its capture. The null device reads back zeros.
        editor_test::headless_editor editor(editor_test::offscreen_options(editor_test::HUD_PROJECT_JSON));
        editor_test::add_hud(editor);
        editor_context &context = editor.context();
        renderer::renderer *instance = context.renderer();
        REQUIRE(instance != nullptr);
        context.screenshots().set_backend(make_renderer_screenshot_backend(context, *instance));
        const std::filesystem::path path = editor.project_directory() / "shots" / "menu.png";
        const core::json::document args = core::json::object({{"path", path.generic_string()}, {"camera", "game"}});

        // Editing there is no game, so no game picture.
        CHECK(editor.fail("view.screenshot", args) == protocol_error_code::COMPONENT_NOT_FOUND);

        (void) editor.ok("play.start");
        editor_test::show_hud(editor);
        editor.pump(2);
        // The editor's window is its own: the game UI draws on no picture until one is named.
        const engine::application &app = context.engine();
        REQUIRE(app.current_game_ui_surface().mode == engine::game_ui_surface_mode::WINDOW);
        CHECK_FALSE(app.game_ui_has_list());
        // The capture waits for a frame drawn into the backend's target, which no camera view draws: only the
        // renderer's UI-only view.
        const core::json::document shot = editor.ok("view.screenshot", args);
        const math::uvec2 window = context.engine_context().window->framebuffer_size();
        CHECK(shot.root()["width"].as_i64() == window.x);
        CHECK(shot.root()["height"].as_i64() == window.y);
        CHECK(std::filesystem::is_regular_file(path));
        // The game picture is the window's again and the backend's target is gone: the game UI draws on nothing.
        CHECK(app.current_game_ui_surface().pictureTarget == 0);
        editor.pump(1);
        CHECK(instance->stats().uiOnlyViews == 0);
        CHECK(instance->stats().uiListsRefused == 0);
        CHECK_FALSE(app.game_ui_has_list());
        (void) editor.ok("play.stop");
    }

    TEST_CASE("view.screenshot - a game UI picture whose game stops while it waits ends and frees the queue") {
        editor_test::headless_editor editor(editor_test::offscreen_options(editor_test::HUD_PROJECT_JSON));
        editor_test::add_hud(editor);
        editor_context &context = editor.context();
        renderer::renderer *instance = context.renderer();
        REQUIRE(instance != nullptr);
        context.screenshots().set_backend(make_renderer_screenshot_backend(context, *instance));
        (void) editor.ok("play.start");
        editor_test::show_hud(editor);
        editor.pump(2);

        editor_test::parked_client client(editor);
        const std::filesystem::path menu = editor.project_directory() / "shots" / "menu.png";
        const std::optional<protocol_response> parked = client.dispatch(
          "view.screenshot",
          core::json::object({{"path", menu.generic_string()}, {"camera", "game"}, {"waitFrames", 5}})
        );
        REQUIRE_FALSE(parked.has_value());
        editor.pump(1);
        const engine::application &app = context.engine();
        CHECK(app.current_game_ui_surface().pictureTarget != 0);
        (void) editor.ok("play.stop");
        const protocol_response stale = client.wait();
        CHECK_FALSE(stale.ok);
        CHECK(stale.errorCode == protocol_error_code::STALE_STATE);
        CHECK_FALSE(std::filesystem::exists(menu));
        // The backend's target is no game picture any more, and the next request is taken.
        CHECK(app.current_game_ui_surface().pictureTarget == 0);
        CHECK(context.screenshots().pending_count() == 0);
        const std::filesystem::path scene = editor.project_directory() / "shots" / "scene.png";
        (void) editor.ok(
          "view.screenshot",
          core::json::object({{"path", scene.generic_string()}, {"camera", "editor"}})
        );
        CHECK(std::filesystem::is_regular_file(scene));
    }

    TEST_CASE("view.screenshot - two sizes keep their own text and each player's share of Game [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        constexpr std::string_view SETTINGS = R"("ui":{"registry":"assets://ui/game.uiregistry.json",
          "default_font":"engine://fonts/inter/inter.font.json"})";
        // A red square at each player's origin. Only the white letters put any green into the blue picture.
        constexpr std::string_view HUD = R"({"format":"conjure.ui","version":1,"kind":"SCREEN",
          "nextNodeId":4,"nextMemberId":1,"contract":{"name":"ScoreHud","properties":[],"events":[]},
          "root":{"id":1,"type":"panel","colour":[0,0,1,1],"children":[
            {"id":2,"type":"panel","colour":[1,0,0,1],"layout":{"pivot":[0,0],
              "x":{"anchor":0,"position":0,"size":{"mode":"FIXED","value":120}},
              "y":{"anchor":0,"position":0,"size":{"mode":"FIXED","value":120}}}},
            {"id":3,"type":"label","text":"Score 42","size":120,"colour":[1,1,1,1],"layout":{"pivot":[0,0],
              "x":{"anchor":0,"position":144,"size":{"mode":"FIT"}},"y":{"anchor":0,"position":0}}}]},
          "bindings":[],"routes":[]})";
        auto options = editor_test::offscreen_options(SETTINGS);
        options.engineArguments = {"--software-adapter", "--gpu-validation", "off"};
        editor_test::headless_editor editor(options);
        editor_test::add_hud(editor, HUD);
        (void) add_camera(editor, "Main", core::json::object({{"isMain", true}}), math::vec3(0.0f));
        (void) editor.ok("play.start");
        editor_test::show_hud(editor);
        auto &context = editor.context();
        auto &drawing = CONJURE_REQUIRE_NOT_NULL(context.renderer());
        auto &runtime = CONJURE_REQUIRE_NOT_NULL(context.engine_context().ui);
        auto &manager = CONJURE_REQUIRE_NOT_NULL(context.engine_context().assets);
        const auto hud = manager.find("assets://ui/hud.ui.json");
        REQUIRE(hud.has_value());
        const auto held = manager.load_blocking(*hud, assets::blocking_load_warning::EXPECTED);
        CONJURE_REQUIRE_OK(held);
        const auto &document = CONJURE_REQUIRE_NOT_NULL(held->get<ui::ui_document>());
        const auto player = runtime.create_context(ui::context_desc{.kind = ui::context_kind::GAME});
        CONJURE_REQUIRE_OK(player);
        const auto screen = runtime.create_instance(*player, document);
        CONJURE_REQUIRE_OK(screen);
        CONJURE_REQUIRE_OK(runtime.show_screen(*screen));

        scene_view panel = {};
        const auto submit = [&]() {
            const auto view = resolve_camera_view(context, "game", panel.target());
            CONJURE_REQUIRE_OK(view);
            panel.submit(*view);
        };
        const auto settle = [&](u32 width, u32 height) {
            const math::uvec2 size(width, height);
            CONJURE_REQUIRE_OK(panel.ensure(drawing, size, rhi::texture_format::RGBA8_UNORM));
            const math::vec2 extent(size);
            auto surface = engine::make_game_ui_surface(math::rect{math::vec2(0.0f), extent}, extent);
            surface.pictureTarget = panel.target().to_u64();
            context.engine().set_game_ui_surface(surface);
            runtime.set_surface(*player, {.min = {extent.x * 0.5f, 0.0f}, .max = extent});
            for (u32 frame = 0; frame < 3; ++frame) {
                submit();
                editor.pump();
            }
            REQUIRE(drawing.stats().uiListsDrawn == 2);
            for (const auto id : {ui::GAME_CONTEXT, *player}) {
                const auto &data = CONJURE_REQUIRE_NOT_NULL(runtime.draw_data_of(id));
                REQUIRE(std::ranges::any_of(data.commands, [](const ui::draw_command &command) {
                    return command.material == ui::draw_material::COVERAGE_TEXT;
                }));
            }
            return drawing.read_back(panel.target());
        };
        const auto before = settle(256, 144);
        CONJURE_REQUIRE_OK(before);
        auto first = make_renderer_screenshot_backend(context, drawing);
        auto second = make_renderer_screenshot_backend(context, drawing);
        screenshot_request large = {};
        large.camera = "game";
        large.width = 1024;
        large.height = 576;
        auto half = large;
        half.width /= 2;
        half.height /= 2;
        CONJURE_REQUIRE_OK(first->begin(large));
        CONJURE_REQUIRE_OK(second->begin(half));
        submit();
        editor.pump();
        CHECK(drawing.stats().uiListsDrawn == 6);
        CHECK(drawing.stats().uiListsRefused == 0);
        const auto after = drawing.read_back(panel.target());
        CONJURE_REQUIRE_OK(after);
        CHECK(std::ranges::equal(after->pixels(), before->pixels()));
        const auto big = first->capture(large);
        const auto small = second->capture(half);
        CONJURE_REQUIRE_OK(big);
        CONJURE_REQUIRE_OK(small);
        const auto gameAt1024 = settle(1024, 576);
        const auto gameAt512 = settle(512, 288);
        CONJURE_REQUIRE_OK(gameAt1024);
        CONJURE_REQUIRE_OK(gameAt512);
        INFO("1024: ", differing_pixels(*big, *gameAt1024));
        INFO("512: ", differing_pixels(*small, *gameAt512));
        CHECK(same_picture(*big, *gameAt1024));
        CHECK(same_picture(*small, *gameAt512));
        for (const auto *image : {&before.value(), &big.value(), &small.value()}) {
            const u32 middle = image->width() / 2;
            for (const u32 start : {0u, middle}) {
                CHECK(image->pixel(start + 2, 2).r == 255);
                bool ink = false;
                for (u32 y = 0; !ink && y < image->height(); ++y) {
                    for (u32 x = start; !ink && x < start + middle; ++x) {
                        ink = image->pixel(x, y).g > 128;
                    }
                }
                CHECK(ink);
            }
        }
        context.engine().set_game_ui_surface({});
        (void) editor.ok("play.stop");
    }

    TEST_CASE("view.screenshot - a game with no camera holds its game UI's pixels [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        editor_test::headless_editor_options options = editor_test::offscreen_options(editor_test::HUD_PROJECT_JSON);
        // No debug layer: WARP runs without the Graphics Tools it needs.
        options.engineArguments = {"--software-adapter", "--gpu-validation", "off"};
        editor_test::headless_editor editor(options);
        REQUIRE(editor.context().screenshots().available());
        editor_test::add_hud(editor);
        (void) editor.ok("play.start");
        editor_test::show_hud(editor);
        editor.pump(2);
        const std::filesystem::path path = editor.project_directory() / "shots" / "hud.png";
        (void) editor.ok("view.screenshot", core::json::object({{"path", path.generic_string()}, {"camera", "game"}}));
        (void) editor.ok("play.stop");

        const core::result<core::image> written = core::image::load_file(path);
        CONJURE_REQUIRE_OK(written);
        const core::image &image = written.value();
        REQUIRE(image.width() > 0);
        REQUIRE(image.height() > 0);
        // The HUD's root panel covers the surface in red.
        const core::rgba8 centre = image.pixel(image.width() / 2, image.height() / 2);
        CAPTURE(static_cast<i32>(centre.r));
        CAPTURE(static_cast<i32>(centre.g));
        CAPTURE(static_cast<i32>(centre.b));
        CAPTURE(static_cast<i32>(centre.a));
        CHECK(centre == core::rgba8{255, 0, 0, 255});
    }
}

#endif
