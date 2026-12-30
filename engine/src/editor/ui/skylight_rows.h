#pragma once

#include <string_view>

namespace conjure::editor {
    class editor_context;
}

namespace conjure::editor::kit {
    class property_section;
}

namespace conjure::editor::ui::skylight_rows {

    inline constexpr std::string_view TYPE = "conjure.renderer.skylight";

    // Scene > Sky still edits the picture. Explain why a change there may not show yet.
    void draw_source(editor_context &context, kit::property_section &section);
}
