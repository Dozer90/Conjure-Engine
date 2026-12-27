#pragma once

#include "conjure/core/platform_detect.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

#include "conjure/core/api.h"
#include "conjure/core/result.h"
#include "conjure/renderer/gltf_importer.h"
#include "conjure/scene/scene_serializer.h"

#include <span>
#include <string_view>

namespace conjure::ecs {
    class component_registry;
}

namespace conjure::renderer {
    class model_asset;
}

namespace conjure::engine {

    /// <summary>
    /// Controls which optional components a model contributes to a prefab.
    /// </summary>
    struct model_prefab_options {
        /// <summary>
        /// Include camera components on camera nodes. The nodes themselves are always kept.
        /// </summary>
        bool importCameras = false;

        /// <summary>What to add to each authored mesh node.</summary>
        renderer::model_collision collision = renderer::model_collision::NONE;

        /// <summary>When enabled, one id per model mesh. Null skips an extra material part.</summary>
        std::span<const assets::asset_id> collisionMeshes = {};
    };

    /// <summary>
    /// Builds a prefab from the model's hierarchy, local transforms, mesh and material references and lights.
    /// An empty name uses the model's name. An unnamed single root takes this name, several roots
    /// share an extra identity root and an empty model yields a single placeholder. The returned
    /// archive borrows the registry, which must outlive it.
    /// Missing scene or required renderer components give UNKNOWN_COMPONENT. Invalid indices and cycles
    /// give BUILDER_INVALID. A hierarchy beyond the scene depth limit gives HIERARCHY_TOO_DEEP.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<scene::prefab_document> convert_model_to_prefab(
      const ecs::component_registry &registry,
      const renderer::model_asset &model,
      std::string_view name = {},
      model_prefab_options options = {}
    );
}

#endif
