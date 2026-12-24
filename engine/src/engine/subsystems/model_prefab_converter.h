#pragma once

#include "conjure/core/platform_detect.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/engine/model_prefab.h"
#include "conjure/renderer/model_asset.h"
#include "conjure/scene/scene_serializer.h"

#include <string_view>

// model_asset -> prefab (docs/design/13_scene.md 3.13): each model node keeps its local transform and
// parent, mesh and material references, lights and, on request, cameras. Component values travel through
// prefab_builder::add_component_json, so the converter needs the renderer components registered in the
// registry it is given (renderer_subsystem does that at startup step 13).

namespace conjure::engine {

    struct model_prefab_stats {
        u32 nodes = 0;
        u32 meshRenderers = 0;
        u32 lights = 0;
        u32 cameras = 0;
    };

    class model_prefab_converter {
        private:
            const ecs::component_registry *mRegistry = nullptr;
            model_prefab_stats mStats = {};

        public:
            explicit model_prefab_converter(const ecs::component_registry &registry);
            ~model_prefab_converter();

            model_prefab_converter(const model_prefab_converter &) = delete;
            model_prefab_converter &operator=(const model_prefab_converter &) = delete;

        public:
            /// <summary>
            /// The implementation of convert_model_to_prefab. A parent may come after its children.
            /// The builder orders the result and checks for cycles and excessive depth.
            /// </summary>
            [[nodiscard]] core::result<scene::prefab_document> convert(
              const renderer::model_asset &model,
              std::string_view name = {},
              model_prefab_options options = {}
            );

            /// <summary>
            /// What the last convert() produced.
            /// </summary>
            [[nodiscard]] const model_prefab_stats &stats() const noexcept {
                return mStats;
            }
    };
}

#endif
