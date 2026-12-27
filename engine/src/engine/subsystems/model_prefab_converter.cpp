#include "engine/subsystems/model_prefab_converter.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

#include "engine/subsystems/renderer_components.h"

#include "conjure/core/json/document.h"
#include "conjure/core/reflect/json_conversion.h"
#include "conjure/core/string_id.h"
#include "conjure/ecs/ecs_error.h"
#include "conjure/engine/model_prefab.h"
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    #include "conjure/physics/components.h"
#endif
#include "conjure/renderer/limits.h"
#include "conjure/scene/components.h"
#include "conjure/scene/prefab.h"
#include "conjure/scene/scene_error.h"

#include <algorithm>
#include <span>
#include <string>
#include <string_view>

using namespace conjure;
using namespace conjure::engine;

namespace {

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    // Physics falls back to the unscaled shape for a collapsed axis. Don't put that solid on a hidden node.
    [[nodiscard]] bool has_collision_scale(std::span<const renderer::model_node> nodes, usize index) {
        math::vec3 scale(1.0f);
        for (usize remaining = nodes.size(); remaining > 0 && index < nodes.size(); --remaining) {
            const auto &node = nodes[index];
            scale *= node.localTransform.scale;
            if (node.parent == renderer::INVALID_INDEX) {
                constexpr f32 MIN_SCALE = 1.0e-6f;
                const auto absolute = glm::abs(scale);
                return absolute.x >= MIN_SCALE && absolute.y >= MIN_SCALE && absolute.z >= MIN_SCALE;
            }
            index = node.parent;
        }
        return false;   // The builder diagnoses invalid hierarchies.
    }
#endif

    /// <summary>
    /// Adds a reflected component value to a prefab node as JSON.
    /// </summary>
    template <typename ComponentType>
    [[nodiscard]] core::result<void> add_component(
      scene::prefab_builder &builder,
      u32 node,
      std::string_view componentName,
      const ComponentType &value
    ) {
        CONJURE_TRY_ASSIGN(const core::json::document json, core::reflect::to_json_document(value));
        return builder.add_component_json(node, core::string_id(componentName), json.root());
    }
}

/*===========================================================================*/
/*===========================================================================*/
// Free functions

core::result<scene::prefab_document> conjure::engine::convert_model_to_prefab(
  const ecs::component_registry &registry,
  const renderer::model_asset &model,
  std::string_view name,
  model_prefab_options options
) {
    if (!scene::scene_component_ids::resolve(registry).is_complete()) {
        return core::make_error(ecs::ecs_error::UNKNOWN_COMPONENT, "model prefabs need the scene components");
    }
    model_prefab_converter converter(registry);
    return converter.convert(model, name, options);
}


/*===========================================================================*/
/*===========================================================================*/
// Constructors and destructors

model_prefab_converter::model_prefab_converter(const ecs::component_registry &registry) :
    mRegistry(&registry) {}

model_prefab_converter::~model_prefab_converter() {}


/*===========================================================================*/
/*===========================================================================*/
// Public methods

core::result<scene::prefab_document> model_prefab_converter::convert(
  const renderer::model_asset &model,
  std::string_view name,
  model_prefab_options options
) {
    mStats = {};
    const bool collision = options.collision != renderer::model_collision::NONE;
    if (collision && options.collisionMeshes.size() != model.meshes().size()) {
        return core::make_error(scene::scene_error::BUILDER_INVALID, "expected collision ids for every model mesh");
    }
#if !defined(CONJURE_WITH_PHYSICS) || !CONJURE_WITH_PHYSICS
    if (collision) {
        return core::make_error(ecs::ecs_error::UNKNOWN_COMPONENT, "model collision needs physics support");
    }
#endif
    scene::prefab_builder builder(*mRegistry);
    const std::string prefabName = name.empty() ? std::string(model.name()) : std::string(name);

    const std::span<const renderer::model_node> nodes = model.nodes();
    const bool addRoot = nodes.empty() ||
      std::ranges::count(nodes, renderer::INVALID_INDEX, &renderer::model_node::parent) > 1;
    const u32 offset = addRoot ? 1u : 0u;
    if (nodes.size() > scene::prefab_builder::NO_PARENT - offset) {
        return core::make_error(scene::scene_error::BUILDER_INVALID, "too many model nodes");
    }
    const std::string_view rootName = prefabName.empty() ? std::string_view("model") : std::string_view(prefabName);
    u32 root = scene::prefab_builder::NO_PARENT;
    if (addRoot) {
        root = builder.add_node(scene::prefab_builder::NO_PARENT, rootName);
    }
    mStats.nodes = offset;

    // Add nodes in model order. The builder resolves parent indices after every node is present.
    for (usize index = 0; index < nodes.size(); ++index) {
        const renderer::model_node &node = nodes[index];
        if (node.parent != renderer::INVALID_INDEX && node.parent >= nodes.size()) {
            return core::make_error(scene::scene_error::BUILDER_INVALID, "invalid parent of node {}", index);
        }
        if (node.mesh != renderer::INVALID_INDEX && node.mesh >= model.meshes().size()) {
            return core::make_error(scene::scene_error::BUILDER_INVALID, "invalid mesh of node {}", index);
        }
        for (const u32 material : node.materials) {
            if (material != renderer::INVALID_INDEX && material >= model.materials().size()) {
                return core::make_error(scene::scene_error::BUILDER_INVALID, "invalid material of node {}", index);
            }
        }
        const u32 parent = node.parent == renderer::INVALID_INDEX ? root : node.parent + offset;
        const scene::local_transform transform = scene::local_transform::from_transform(node.localTransform);
        const bool unnamedRoot = parent == scene::prefab_builder::NO_PARENT && node.name.empty();
        const u32 added = builder.add_node(parent, unnamedRoot ? rootName : std::string_view(node.name), transform);
        ++mStats.nodes;

        if (node.mesh != renderer::INVALID_INDEX) {
            renderer::mesh_renderer_component meshRenderer = {};
            meshRenderer.mesh = assets::asset_ref<renderer::mesh_asset>(model.meshes()[node.mesh]);
            for (u32 slot = 0; slot < renderer::MAX_MATERIAL_SLOTS; ++slot) {
                const u32 material = node.materials[slot];
                if (material != renderer::INVALID_INDEX) {
                    const assets::asset_id &materialId = model.materials()[material];
                    meshRenderer.materials[slot] = assets::asset_ref<renderer::material_asset>(materialId);
                }
            }
            CONJURE_TRY(add_component(builder, added, renderer::MESH_RENDERER_COMPONENT_TYPE_NAME, meshRenderer));
            ++mStats.meshRenderers;
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
            if (collision && !options.collisionMeshes[node.mesh].is_null() && has_collision_scale(nodes, index)) {
                const assets::asset_ref<physics::collision_mesh_asset> shape(options.collisionMeshes[node.mesh]);
                if (options.collision == renderer::model_collision::EXACT) {
                    CONJURE_TRY(add_component(
                      builder, added, "conjure.physics.mesh_collider", physics::mesh_collider{.mesh = shape}
                    ));
                } else {
                    CONJURE_TRY(add_component(
                      builder, added, "conjure.physics.convex_collider", physics::convex_collider{.mesh = shape}
                    ));
                }
            }
#endif
        }
        if (node.hasLight) {
            renderer::light_component light = {};
            light.lightData = node.lightData;
            CONJURE_TRY(add_component(builder, added, renderer::LIGHT_COMPONENT_TYPE_NAME, light));
            ++mStats.lights;
        }
        if (options.importCameras && node.hasCamera) {
            renderer::camera_component camera = {};
            camera.cameraData = node.cameraData;
            CONJURE_TRY(add_component(builder, added, renderer::CAMERA_COMPONENT_TYPE_NAME, camera));
            ++mStats.cameras;
        }
    }
    return builder.build(prefabName);
}

#endif
