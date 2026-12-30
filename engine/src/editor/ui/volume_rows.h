#pragma once

#include <string_view>

namespace conjure::editor::kit {
    class property_section;
}

namespace conjure::editor::ui::volume_rows {

    inline constexpr std::string_view TYPE = "conjure.renderer.post_process_volume";

    // A full-width heading shared by Post Process Volume and Skylight.
    void heading(kit::property_section &section, std::string_view text);

    // Persist still lists each pin by its own JSON pointer. Either one reveals the value's row.
    [[nodiscard]] std::string_view reveal_key(std::string_view pointer) noexcept;
}
