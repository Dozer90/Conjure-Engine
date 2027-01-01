#pragma once

#include "conjure/core/json/document.h"

#include <string_view>

namespace conjure::editor {
    class editor_context;
}

namespace conjure::editor::ui {
    class inspector_selection;
    struct script_key;
}

namespace conjure::editor::ui::component_values {

    // Read once when the popup opens. Never act on an unrelated clipboard change mid-click.
    [[nodiscard]] core::json::document read(editor_context &context);

    // An empty section is the object's menu, where only As New belongs. A write ends the section's draw.
    [[nodiscard]] bool draw(
      editor_context &context,
      const core::json::document &clipboard,
      inspector_selection *selection,
      std::string_view section,
      const script_key &script
    );
}
