#include "platform/user_directories_internal.h"

#include "conjure/core/error.h"

#include <filesystem>
#include <string_view>

// The host-independent rules of platform::user_config_directory() and user_documents_directory()
// (docs/design/11_platform.md P16). The paths are compared character by character instead of through
// std::filesystem::path::is_absolute(), whose answer belongs to the host: on Windows "/home/user" has no root name, on
// Linux "C:/Users" is a relative name.

using namespace conjure;
using namespace conjure::platform;
using namespace conjure::platform::detail;

namespace {
    using path_char = std::filesystem::path::value_type;

    // The folder names the conventions use: capitalised where the operating system's own folders are, lower case
    // under ~/.config as XDG applications do.
    constexpr std::string_view WINDOWS_FOLDER_NAME = "Conjure";
    constexpr std::string_view XDG_FOLDER_NAME = "conjure";
    constexpr std::string_view MACOS_FOLDER_NAME = "Conjure";

    [[nodiscard]] bool is_separator(path_char character, bool backslashToo) noexcept {
        return character == static_cast<path_char>('/') || (backslashToo && character == static_cast<path_char>('\\'));
    }

    [[nodiscard]] bool is_drive_letter(path_char character) noexcept {
        return (character >= static_cast<path_char>('A') && character <= static_cast<path_char>('Z')) ||
          (character >= static_cast<path_char>('a') && character <= static_cast<path_char>('z'));
    }

    /// <summary>
    /// The first of the two candidates that is absolute for the convention, or an empty path.
    /// </summary>
    [[nodiscard]] std::filesystem::path first_absolute(
      user_config_convention convention,
      const std::filesystem::path &preferred,
      const std::filesystem::path &fallback
    ) {
        if (is_absolute_for(convention, preferred)) {
            return preferred;
        }
        if (is_absolute_for(convention, fallback)) {
            return fallback;
        }
        return {};
    }
}

bool conjure::platform::detail::is_absolute_for(
  user_config_convention convention,
  const std::filesystem::path &path
) noexcept {
    const std::filesystem::path::string_type &text = path.native();
    if (convention != user_config_convention::WINDOWS) {
        return !text.empty() && is_separator(text[0], false);
    }

    // "C:\..." or "C:/...": a drive letter, a colon and a separator ("C:" alone and "C:x" are relative to the
    // drive's current folder).
    if (text.size() >= 3 && is_drive_letter(text[0]) && text[1] == static_cast<path_char>(':')) {
        return is_separator(text[2], true);
    }

    // "\\server\share" and the device forms "\\?\C:\" and "\\.\": two leading separators and a name.
    return text.size() >= 3 && is_separator(text[0], true) && is_separator(text[1], true) &&
      !is_separator(text[2], true);
}

core::result<std::filesystem::path> conjure::platform::detail::resolve_user_config_directory(
  user_config_convention convention,
  const user_config_environment &environment
) {
    if (convention == user_config_convention::WINDOWS) {
        if (is_absolute_for(convention, environment.appData)) {
            return (environment.appData / WINDOWS_FOLDER_NAME).lexically_normal();
        }
        if (is_absolute_for(convention, environment.userProfile)) {
            return (environment.userProfile / "AppData" / "Roaming" / WINDOWS_FOLDER_NAME).lexically_normal();
        }
        return core::error(
          core::error_code::NOT_FOUND,
          "no user configuration folder: neither APPDATA nor USERPROFILE names an absolute folder"
        );
    }

    if (convention == user_config_convention::XDG && is_absolute_for(convention, environment.xdgConfigHome)) {
        return (environment.xdgConfigHome / XDG_FOLDER_NAME).lexically_normal();
    }

    const std::filesystem::path home = first_absolute(convention, environment.home, environment.accountHome);
    if (home.empty()) {
        return core::error(
          core::error_code::NOT_FOUND,
          "no user configuration folder: neither HOME nor the user database names an absolute home folder"
        );
    }
    if (convention == user_config_convention::MACOS) {
        return (home / "Library" / "Application Support" / MACOS_FOLDER_NAME).lexically_normal();
    }
    return (home / ".config" / XDG_FOLDER_NAME).lexically_normal();
}

core::result<std::filesystem::path> conjure::platform::detail::resolve_user_documents_directory(
  user_config_convention convention,
  const user_config_environment &environment
) {
    constexpr std::string_view DOCUMENTS = "Documents";
    if (convention == user_config_convention::WINDOWS) {
        if (is_absolute_for(convention, environment.documents)) {
            return environment.documents.lexically_normal();
        }
        if (is_absolute_for(convention, environment.userProfile)) {
            return (environment.userProfile / DOCUMENTS).lexically_normal();
        }
        return core::error(
          core::error_code::NOT_FOUND,
          "no documents folder: neither the system nor USERPROFILE names an absolute folder"
        );
    }
    const std::filesystem::path home = first_absolute(convention, environment.home, environment.accountHome);
    if (home.empty()) {
        return core::error(
          core::error_code::NOT_FOUND,
          "no home folder: neither HOME nor the user database names an absolute one"
        );
    }
    if (convention == user_config_convention::MACOS) {
        return (home / DOCUMENTS).lexically_normal();
    }
    return home.lexically_normal();
}
