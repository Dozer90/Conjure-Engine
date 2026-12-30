#pragma once

#include <string_view>

namespace conjure::editor::ui::volume_rows {

    inline constexpr std::string_view TYPE = "conjure.renderer.post_process_volume";

    // Persist still lists each pin by its own JSON pointer. Either one reveals the value's row.
    [[nodiscard]] std::string_view reveal_key(std::string_view pointer) noexcept;
}
