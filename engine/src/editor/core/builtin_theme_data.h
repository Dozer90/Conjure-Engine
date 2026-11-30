#pragma once

#include "conjure/core/types.h"

#include <span>
#include <string_view>

// The built-in theme files (docs/design/04_editor.md 3.15) as the build embedded them: engine/src/editor/CMakeLists.txt
// runs core/themes/embed_builtin_themes.cmake over core/themes/*.conjure-theme.json, which writes
// builtin_theme_data.cpp into the build tree, so the JSON files stay the one copy of the values. Midnight comes
// first: the other built-ins fall back to it.

namespace conjure::editor::builtin_theme_data {

    struct theme_file {
        std::string_view fileName = {};     // "midnight.conjure-theme.json"
        std::span<const u8> json = {};      // the file's bytes (UTF-8)
    };

    /// <summary>
    /// The embedded files, Midnight first, then in the order the CMake list names them.
    /// </summary>
    [[nodiscard]] std::span<const theme_file> files() noexcept;
}
