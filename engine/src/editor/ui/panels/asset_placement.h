#pragma once

#include "conjure/core/math.h"
#include "conjure/core/uuid.h"

#include <functional>
#include <memory>
#include <optional>

namespace conjure::editor {
    class editor_context;
}

namespace conjure::editor::ui {

    /// <summary>
    /// A Hierarchy drop keeps the local transform. A Scene drop supplies a point in world space.
    /// </summary>
    struct asset_placement {
        core::uuid parent = {};
        std::optional<math::vec3> position = std::nullopt;
        bool keepDepth = false;
        bool supported = false;
        std::weak_ptr<core::uuid> reveal = {};    // the receiving tree may close during import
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
    /// On release, place and select one sprite or prefab instance. A model creates its prefab if necessary.
    /// </summary>
    void place_asset(editor_context &context, const core::uuid &id, const asset_placement &target);

}
