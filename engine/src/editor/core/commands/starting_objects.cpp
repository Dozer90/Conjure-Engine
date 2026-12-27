#include "editor/core/commands/starting_objects.h"

#include "editor/core/commands/command_support.h"

#include "conjure/editor/editor_context.h"

#include "conjure/assets/asset_meta.h"
#include "conjure/core/reflect/json_conversion.h"
#include "conjure/core/string_id.h"
#include "conjure/core/vfs/file_system.h"
#include "conjure/ecs/world.h"
#include "conjure/engine/main_camera.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/components.h"
#endif

#include <algorithm>
#include <format>
#include <string>

namespace conjure::editor::support {

    core::result<core::uuid> starting_asset(
      editor_context &context,
      std::string_view path,
      std::string_view importer,
      std::string_view part
    ) {
        auto &files = context.filesystem();
        const auto meta = assets::read_asset_meta(files, assets::meta_path_of(path));
        if (!files.exists(path) || !meta.has_value() || meta.value().importerId != importer) {
            return invalid_args(std::format("Missing or invalid installed asset '{}'", path));
        }
        if (part.empty()) {
            return meta.value().id;
        }
        const auto *entry = meta.value().find_sub_asset(part);
        if (entry == nullptr) {
            return invalid_args(std::format("Missing part '{}' in '{}'", part, path));
        }
        return entry->id;
    }

    core::result<core::json::document> shape_components(editor_context &context, std::string_view kind) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        const auto path = std::format("engine://shapes/{}.glb", kind);
        CONJURE_TRY_ASSIGN(const auto mesh, starting_asset(context, path, "conjure.renderer.gltf", "mesh/0"));
        CONJURE_TRY_ASSIGN(
          const auto material,
          starting_asset(context, "engine://shapes/neutral.cmat", "conjure.renderer.material")
        );
        renderer::mesh_renderer_component model = {};
        model.mesh = decltype(model.mesh)(mesh);
        model.materials[0] = assets::asset_ref<renderer::material_asset>(material);
        CONJURE_TRY_ASSIGN(const auto values, core::reflect::to_json_document(model));
        auto components = core::json::object({{"mesh_renderer", values}});
        if (kind == "plane") {
            // Put the full thickness below the visible face, with no triangle seam across the ground.
            components.set("box_collider", core::json::object({
              {"halfExtents", core::json::array({5.0f, 0.1f, 5.0f})},
              {"offset", core::json::array({0.0f, -0.1f, 0.0f})},
            }));
        } else if (kind == "cylinder") {
            CONJURE_TRY_ASSIGN(
              const auto hull,
              starting_asset(context, "engine://shapes/cylinder-hull.obj", "conjure.physics.collision_mesh_importer")
            );
            components.set("conjure.physics.convex_collider", core::json::object({{"mesh", hull.to_string()}}));
        } else if (kind == "capsule") {
            components.set("capsule_collider", core::json::object({{"radius", 0.25f}, {"halfHeight", 0.25f}}));
        } else {
            components.set(kind == "sphere" ? "sphere_collider" : "box_collider", core::json::document::object());
        }
        return components;
#else
        (void) context;
        (void) kind;
        return invalid_args(std::string(NEEDS_RENDERER));
#endif
    }

    core::result<core::json::document> expand_kind(editor_context &context, const core::json::value &args) {
        if (args.contains("components")) {
            return invalid_args("Choose either kind or components");
        }
        const auto kind = args["kind"].as_string();
        const auto object = std::ranges::find(STARTING_OBJECTS, kind, &starting_object::kind);
        if (object == STARTING_OBJECTS.end()) {
            return invalid_args("Unknown object kind");
        }
        if (!object->unavailable.empty()) {
            return invalid_args(std::format("{} {}", object->name, object->unavailable));
        }
        auto components = core::json::document::object();
        if (object->group == "Shape") {
            CONJURE_TRY_ASSIGN(components, shape_components(context, kind));
        } else if (object->group == "Light") {
            const char *type = kind == "point" ? "POINT" : (kind == "spot" ? "SPOT" : "DIRECTIONAL");
            auto light = core::json::object({{"type", type}});
            if (kind == "point") {
                light.set("innerRange", 1.0f);
            }
            components.set("light", core::json::object({{"lightData", light}}));
        } else if (kind == "camera") {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            const ecs::world &world = context.world();
            const auto current = engine::find_main_camera(world);
            // The picker also returns a non-main fallback. Only an active main camera claims the role.
            // The engine module names the renderer components in the ECS, so the editor reads one by its registered id.
            const auto *camera = current.is_null() ? nullptr : static_cast<const renderer::camera_component *>(
              world.get_raw(current, context.components().find(core::string_id(renderer::CAMERA_COMPONENT_TYPE_NAME)))
            );
            const bool main = camera == nullptr || !camera->isMain;
            components.set("camera", core::json::object({{"isMain", main}}));
#endif
        } else {
            components.set(kind == "sprite" ? "sprite" : "conjure.audio.audio_source", core::json::document::object());
        }
        auto expanded = core::json::document::from_value(args);
        expanded.erase("kind");
        if (!args.contains("name")) {
            expanded.set("name", object->name);
        }
        if (args.contains("position")) {
            CONJURE_TRY_ASSIGN(const auto position, read_vec3(args["position"], "args.position"));
            components.set("transform", core::json::object({{"position", vec3_json(position)}}));
            expanded.erase("position");
        }
        expanded.set("components", components);
        return expanded;
    }
}
