#pragma once

#include <string_view>

// The line under the toolbar while the project is open in Safe Mode (docs/design/04_editor.md D27): what is off and the
// button that turns it on. A fixed bar like the toolbar, drawn with the widget kit alone, so it cannot be closed or
// lost. The workspace draws it right after the toolbar and carries out the press.

namespace conjure::editor::ui::safe_mode_bar {

    /// <summary>
    /// The ImGui window name of the bar, and the kit keys of its frame and its button, as the frame record lists them.
    /// </summary>
    inline constexpr std::string_view WINDOW_NAME = "##conjure_safe_mode";
    inline constexpr std::string_view BAR_KEY = "safe_mode";
    inline constexpr std::string_view TRUST_KEY = "safe_mode.trust";

    inline constexpr std::string_view MESSAGE = "Safe Mode: scripts and modules are off, so the game can't play";

    /// <summary>
    /// Draws the bar for this frame; true in the frame Trust and Reload is pressed. Nothing without a current kit
    /// context.
    /// </summary>
    [[nodiscard]] bool draw();
}
