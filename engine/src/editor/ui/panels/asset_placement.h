#pragma once

#include "conjure/core/math.h"
#include "conjure/core/uuid.h"

#include <functional>
#include <optional>

namespace conjure::editor {
    class editor_context;
}

namespace conjure::editor::ui {

    /// <summary>
    /// A Hierarchy drop keeps the prefab's local transform. A Scene drop supplies a point in world space.
    /// </summary>
    struct asset_placement {
        core::uuid parent = {};
        std::optional<math::vec3> position = std::nullopt;
        bool keepDepth = false;
    };

    /// <summary>
    /// The primary asset carried from List or Tiles over this window, excluding popups and other kit drags.
    /// </summary>
    [[nodiscard]] std::optional<core::uuid> dragged_asset();

    /// <summary>
    /// Wait for the asset and its dependencies. Only place into the scene and Play state the user meant.
    /// </summary>
    void wait_to_place(editor_context &context, const core::uuid &id, std::function<void()> place);

    /// <summary>
    /// On release, create a model's missing prefab if necessary, instantiate, position and select the root.
    /// </summary>
    void place_asset(editor_context &context, const core::uuid &id, const asset_placement &target);

}
