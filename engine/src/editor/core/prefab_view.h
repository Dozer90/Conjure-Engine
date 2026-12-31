#pragma once

#include "conjure/editor/editor_camera.h"
#include "conjure/editor/scene_assets.h"

#include "conjure/assets/asset_types.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/ecs/entity_archive.h"
#include "conjure/ecs/world.h"
#include "conjure/scene/scene.h"

#include <memory>
#include <string>

namespace conjure::editor {
    class editor_context;

    // A snapshot of the source, independent of both the level and the copy that led here. Release the
    // world before its asset handles. Nothing from this document ever enters the level's history.
    struct prefab_view {
        assets::asset_id id = {};
        u64 token = 0;
        std::string name = {};
        std::string path = {};
        std::string previousTitle = {};
        bool fromModel = false;
        scene_assets assets = {};
        ecs::world world;
        scene::scene scene;
        editor_camera camera = {};
        ecs::entity root = {};
        ecs::entity selected = {};

        explicit prefab_view(editor_context &context);
        ~prefab_view();
        prefab_view(const prefab_view &) = delete;
        prefab_view &operator=(const prefab_view &) = delete;

        void focus(ecs::entity entity);
    };

    namespace support {
        [[nodiscard]] core::result<std::shared_ptr<const ecs::entity_archive>> prefab_source(
          editor_context &context,
          const assets::asset_id &id
        );
    }
}
