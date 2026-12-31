#pragma once

#include "conjure/ecs/entity.h"

#include <string_view>
#include <vector>

namespace conjure::editor {
    class editor_context;
}

namespace conjure::editor::kit {
    class property_section;
}

namespace conjure::editor::ui::volume_rows {

    inline constexpr std::string_view TYPE = "conjure.renderer.post_process_volume";

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    // A link can change the selection. Stop drawing the old component when it does.
    [[nodiscard]] bool priority_notes(
      editor_context &context,
      kit::property_section &section,
      ecs::entity selected,
      bool onCamera,
      std::vector<std::string_view> &cameraFields
    );
#endif

    // A full-width heading shared by Post Process Volume and Skylight.
    void heading(kit::property_section &section, std::string_view text);

    // Persist still lists each pin by its own JSON pointer. Either one reveals the value's row.
    [[nodiscard]] std::string_view reveal_key(std::string_view pointer) noexcept;
}
