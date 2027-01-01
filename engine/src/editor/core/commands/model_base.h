#pragma once

#include "conjure/editor/editor_context.h"

#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/scene/prefab_nested.h"

#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace conjure::editor::support {
    struct model_prefab_write;
}

namespace conjure::editor::model_base {

    // The last pure model is reconstructed only for a prefab with applied changes. Nothing here enters the cook.
    struct history {
        scene::prefab_file applied = {};
        std::vector<scene::file_entity> original = {};
        core::json::document lost = core::json::document::array();
        std::map<core::uuid, core::json::document> returned = {};
        std::set<core::uuid> noCollider = {};
    };

    [[nodiscard]] bool matches(core::json::document &file, core::json::value stamp);

    // All editor-authored replacements pass here before reserving Undo. Undo and Redo restore the sealed bytes.
    [[nodiscard]] core::result<void> record_edit(
      editor_context &context, const core::uuid &id, std::string_view before, std::string &after
    );

    [[nodiscard]] core::result<history> read(
      core::json::value file, const ecs::component_registry &registry
    );

    [[nodiscard]] core::result<core::json::document> changes(
      const scene::file_entity &part, const scene::file_entity &base, const ecs::component_registry &registry
    );

    [[nodiscard]] core::result<void> restore(
      scene::file_entity &part, core::json::value changes, const ecs::component_registry &registry
    );

    [[nodiscard]] core::result<core::json::document> lost_edit(
      const scene::file_entity *part, const scene::file_entity &base, const history &data,
      const ecs::component_registry &registry
    );

    [[nodiscard]] core::result<void> merge(
      core::json::document &file, history &data, const ecs::component_registry &registry,
      support::model_prefab_write &write
    );

    [[nodiscard]] core::result<void> seal(
      core::json::document &file, core::json::value stamp, const history &data,
      const ecs::component_registry &registry, std::string &text
    );

    // Duplicate has already remapped every model and sub-asset ID in the authenticated source.
    [[nodiscard]] core::result<void> seal_copy(
      core::json::document &file, core::json::value stamp, std::string &text
    );

}
