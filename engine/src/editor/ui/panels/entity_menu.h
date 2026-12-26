#pragma once

#include "conjure/core/math.h"
#include "conjure/core/uuid.h"

namespace conjure::editor {
    class editor_context;
}

namespace conjure::editor::ui::entity_menu {

    void create(editor_context &context, core::uuid parent = {}, math::vec3 position = math::vec3(0.0f));
    void duplicate(editor_context &context);
    void destroy_selection(editor_context &context, core::uuid menuTarget = {});

    // The caller owns the popup. True requests inline rename in the Hierarchy.
    [[nodiscard]] bool draw(editor_context &context, core::uuid target);
}
