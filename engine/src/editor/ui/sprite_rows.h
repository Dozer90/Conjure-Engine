#pragma once

#include "conjure/core/uuid.h"

#include <string>
#include <string_view>

namespace conjure::editor {
    class editor_context;
}

namespace conjure::editor::kit {
    class property_section;
}

namespace conjure::editor::ui {
    class inspector_selection;
    class property_drawer_registry;
    struct property_marks;
}

namespace conjure::editor::ui::sprite_rows {

    inline constexpr std::string_view PICTURE = "conjure.renderer.sprite";
    inline constexpr std::string_view ANIMATION = "conjure.renderer.sprite_animation";

    // A lone animation keeps its ordinary component section, even with no usable texture.
    [[nodiscard]] bool paired(editor_context &context, core::uuid guid);

    void copy_pair(editor_context &context, core::uuid guid);
    void remove(editor_context &context);

    void draw(
      editor_context &context,
      kit::property_section &section,
      const property_drawer_registry &drawers,
      inspector_selection *selection,
      std::string_view scope,
      const property_marks &pins,
      std::string &needsChoice
    );
}
