#pragma once

#include "conjure/core/types.h"

#include <span>
#include <string_view>

// The built-in icons of the widget kit (docs/design/04b_editor_widget_kit.md 3.16.6) as the build embedded them:
// engine/src/editor/CMakeLists.txt runs kit/icons/embed_builtin_icons.cmake over kit/icons/*.svg, which writes
// builtin_icon_data.cpp into the build tree, so the SVG files stay the one copy of the icons.

namespace conjure::editor::kit::builtin_icon_data {

    struct icon_file {
        std::string_view name = {};         // "tool.select": the file name without ".svg"
        std::span<const u8> svg = {};       // the file's bytes (UTF-8)
    };

    /// <summary>
    /// The embedded files in the order the CMake list names them.
    /// </summary>
    [[nodiscard]] std::span<const icon_file> files() noexcept;

    /// <summary>
    /// The embedded icons' names, in the same order.
    /// </summary>
    [[nodiscard]] std::span<const std::string_view> names() noexcept;
}
