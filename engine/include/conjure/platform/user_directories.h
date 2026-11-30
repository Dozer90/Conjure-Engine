#pragma once

#include "conjure/core/api.h"
#include "conjure/core/result.h"

#include <filesystem>

// Per-user folders of the operating system (docs/design/11_platform.md P16). The editor keeps its per-user
// preferences there (04_editor.md D12, 3.15): the active theme, the user themes and the recent projects.

namespace conjure::platform {

    /// <summary>
    /// The folder for Conjure's per-user configuration: %APPDATA%/Conjure on Windows (USERPROFILE/AppData/Roaming
    /// when APPDATA is unset), $XDG_CONFIG_HOME/conjure on Linux (~/.config/conjure when the variable is unset,
    /// empty or relative, as the XDG Base Directory specification asks) and ~/Library/Application Support/Conjure
    /// on macOS, where the home folder is $HOME or, when that is unset or relative, the user database's entry.
    /// The path is absolute and lexically normal; the folder is not created and may not exist yet. NOT_FOUND when
    /// no absolute home or application-data folder can be found. Main thread only (P8): it reads the process
    /// environment, which another thread could be changing.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<std::filesystem::path> user_config_directory();
}
