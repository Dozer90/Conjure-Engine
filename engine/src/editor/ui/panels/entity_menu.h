#pragma once

#include "conjure/core/json/document.h"
#include "conjure/core/math.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/entity.h"

#include <optional>
#include <span>
#include <string_view>

namespace conjure::editor {
    class editor_context;
    struct command_request;
    struct script_removal;
}

namespace conjure::editor::ui::entity_menu {

    // True only when the command has finished and its new objects are selected.
    [[nodiscard]] bool create(editor_context &context, core::uuid parent = {}, math::vec3 position = math::vec3(0.0f));
    [[nodiscard]] bool create_and_select(editor_context &context, core::json::document args);
    // The root is the document itself. Copy and Rename are fine, replacing or removing it is not.
    [[nodiscard]] bool includes_root(editor_context &context);
    [[nodiscard]] bool duplicate(editor_context &context);
    // Apply a selection edit only when all steps succeed and fit together in the history. False when they did not, and
    // without a step. Most callers have nothing to add, and the log has said why.
    bool edit_selection(
      editor_context &context,
      std::string_view label,
      std::span<const command_request> steps,
      script_removal *removeScript = nullptr
    );
    [[nodiscard]] bool select_copy(editor_context &context, const core::json::document &answer);
    void destroy_selection(editor_context &context, core::uuid menuTarget = {});
    void draw_camera_action(editor_context &context, ecs::entity openedFor, ecs::entity current);

    // The caller owns the popup and passes the request on to the Hierarchy.
    struct menu_result {
        bool rename = false;
        bool created = false;
        bool paste = false;
    };

    // Scene positions make roots. Lift only on a 3D surface or ground. Without a position,
    // roots stand at the world origin and children start at their parent's origin.
    [[nodiscard]] bool draw_kinds(
      editor_context &context,
      core::uuid parent = {},
      std::optional<math::vec3> position = std::nullopt,
      bool lift = true
    );
    [[nodiscard]] menu_result draw(
      editor_context &context,
      core::uuid target,
      ecs::entity camera,
      u64 clipboard,
      std::optional<math::vec3> position = std::nullopt,
      bool lift = true
    );
}
