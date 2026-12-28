#pragma once

#include "conjure/core/api.h"
#include "conjure/core/result.h"

#include <filesystem>

// Per-user folders of the operating system (docs/design/11_platform.md P16). The editor keeps its per-user
// preferences in the first one (04_editor.md D12, 3.15): the active theme, the user themes and the recent projects.
// The second one is where it offers to put a person's first project.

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

    /// <summary>
    /// The folder a person keeps their own files in: the Documents folder on Windows, wherever the person moved it
    /// (USERPROFILE/Documents when the system names none), ~/Documents on macOS, and the home folder itself on Linux,
    /// whose systems name such a folder in the person's language or not at all. The home folder is the one of
    /// user_config_directory(). The path is absolute and lexically normal; the folder may not exist. NOT_FOUND when no
    /// such folder can be found. Main thread only, for the same reason.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<std::filesystem::path> user_documents_directory();
}
