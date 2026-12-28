#pragma once

// The rules behind platform::user_config_directory() and user_documents_directory(), separated from the
// operating-system calls so every platform's rule is tested on every host (tests may not read the environment). The
// backends (user_directories_windows.cpp, user_directories_posix.cpp) only gather the values below and pick the
// convention. Private to engine/src/platform.

#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <filesystem>

namespace conjure::platform::detail {

    /// <summary>
    /// Which operating system's rule names the user configuration folder.
    /// </summary>
    enum class user_config_convention : u8 {
        WINDOWS = 0,    // %APPDATA%/Conjure
        XDG,            // $XDG_CONFIG_HOME/conjure (Linux and the other free desktops)
        MACOS           // ~/Library/Application Support/Conjure
    };

    /// <summary>
    /// The values the rule reads, as the backend found them; an empty path means unset. Only the members of the
    /// chosen convention matter.
    /// </summary>
    struct user_config_environment {
        std::filesystem::path appData = {};         // WINDOWS: %APPDATA%
        std::filesystem::path userProfile = {};     // WINDOWS: %USERPROFILE%, used when APPDATA is unusable
        std::filesystem::path documents = {};       // WINDOWS: the system's Documents folder
        std::filesystem::path xdgConfigHome = {};   // XDG: $XDG_CONFIG_HOME
        std::filesystem::path home = {};            // XDG, MACOS: $HOME
        std::filesystem::path accountHome = {};     // XDG, MACOS: the user database's home, used when $HOME is unusable
    };

    /// <summary>
    /// True when 'path' is absolute by the rules of the convention's operating system, whatever the host: a drive
    /// root ("C:\" or "C:/") or a UNC / device path ("\\server\share", "\\?\C:\") for WINDOWS, a leading '/' for
    /// XDG and MACOS. Lexical only.
    /// </summary>
    [[nodiscard]] bool is_absolute_for(user_config_convention convention, const std::filesystem::path &path) noexcept;

    /// <summary>
    /// The user configuration folder the convention names for the environment, lexically normal:
    /// WINDOWS: appData/Conjure, or userProfile/AppData/Roaming/Conjure when appData is not absolute;
    /// XDG: xdgConfigHome/conjure, or <home>/.config/conjure when xdgConfigHome is not absolute (a relative value
    /// is ignored, as the XDG Base Directory specification asks);
    /// MACOS: <home>/Library/Application Support/Conjure.
    /// <home> is 'home' when absolute, otherwise 'accountHome' when absolute. NOT_FOUND when no value the rule
    /// needs is absolute.
    /// </summary>
    [[nodiscard]] core::result<std::filesystem::path> resolve_user_config_directory(
      user_config_convention convention,
      const user_config_environment &environment
    );

    /// <summary>
    /// The folder of a person's own files by the convention, lexically normal: WINDOWS: 'documents', or
    /// userProfile/Documents when it is not absolute; XDG: <home>; MACOS: <home>/Documents, with <home> as above.
    /// NOT_FOUND when no value the rule needs is absolute.
    /// </summary>
    [[nodiscard]] core::result<std::filesystem::path> resolve_user_documents_directory(
      user_config_convention convention,
      const user_config_environment &environment
    );
}
