#pragma once

#include <functional>
#include <string_view>

namespace conjure::editor::kit {
    struct rect;
}

namespace conjure::editor::kit::detail {

    /// <summary>
    /// A right-aligned menu of scrolling choices above one fixed action. Draw the choices with menu_choice and
    /// close_current_popup on selection. Returns true only when the action below the separator is pressed.
    /// </summary>
    [[nodiscard]] bool choice_menu(
      std::string_view key,
      const rect &anchor,
      const std::function<void()> &choices,
      std::string_view action,
      std::string_view label
    );
}
