#pragma once

#include "conjure/core/json/document.h"
#include "conjure/core/math.h"
#include "conjure/core/uuid.h"

#include <optional>

namespace conjure::editor {
    class editor_context;
}

namespace conjure::editor::ui::entity_menu {

    // True only when the command has finished and its new objects are selected.
    [[nodiscard]] bool create(editor_context &context, core::uuid parent = {}, math::vec3 position = math::vec3(0.0f));
    [[nodiscard]] bool duplicate(editor_context &context);
    [[nodiscard]] bool select_copy(editor_context &context, const core::json::document &answer);
    void destroy_selection(editor_context &context, core::uuid menuTarget = {});

    // The caller owns the popup and passes the request on to the Hierarchy.
    struct menu_result {
        bool rename = false;
        bool created = false;
    };

    // With a Scene view hit the new kind is a root standing there. Else it starts at its parent's origin.
    [[nodiscard]] bool draw_kinds(
      editor_context &context,
      core::uuid parent = {},
      std::optional<math::vec3> surface = std::nullopt
    );
    [[nodiscard]] menu_result draw(
      editor_context &context,
      core::uuid target,
      std::optional<math::vec3> surface = std::nullopt
    );
}
