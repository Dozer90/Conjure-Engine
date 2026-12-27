#include "conjure/platform/file_opener.h"
#include "platform/file_opener_internal.h"

#include "conjure/platform/native_handle.h"
#include "conjure/platform/platform_error.h"
#include "conjure/platform/window.h"

#include "conjure/core/assert.h"
#include "conjure/core/error.h"
#include "conjure/core/jobs/main_thread.h"
#include "conjure/core/native_path.h"

#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <system_error>

// The half of file_opener.h every system shares: what is refused before the desktop is asked, and the POSIX programs'
// arguments (file_opener_internal.h), which the tests check on every host.

using namespace conjure;
using namespace conjure::platform;

namespace {

    /// <summary>
    /// A path from UTF-8 text, through char8_t: a narrow string would be read in the ANSI code page on Windows.
    /// </summary>
    [[nodiscard]] std::filesystem::path opener_path_from_utf8(std::string_view text) {
        return std::filesystem::path(std::u8string(text.begin(), text.end()));
    }

    [[nodiscard]] std::string opener_utf8_from_path(const std::filesystem::path &path) {
        const std::u8string text = path.generic_u8string();
        return std::string(text.begin(), text.end());
    }

    [[nodiscard]] core::result<void> open_checked(
      window &owner,
      std::string_view path,
      detail::open_action action
    ) {
        CONJURE_ASSERT(core::jobs::is_main_thread(), "a file is opened from the main thread");
        const std::filesystem::path file = opener_path_from_utf8(path);
        if (!file.is_absolute()) {
            return core::make_error(core::error_code::INVALID_ARGUMENT, std::format("'{}' is not absolute", path));
        }
        std::error_code error = {};
        if (action == detail::open_action::OPEN_FOLDER) {
            if (path.find('\0') != std::string_view::npos ||
                !std::filesystem::is_directory(core::native_path(file), error)) {
                return core::make_error(core::error_code::NOT_FOUND, std::format("There is no folder '{}'.", path));
            }
        } else if (!std::filesystem::is_regular_file(core::native_path(file), error)) {
            return core::make_error(core::error_code::NOT_FOUND, std::format("There is no file '{}'.", path));
        }
        if (owner.native_handle().kind == native_handle_kind::NONE) {
            return core::make_error(
              platform_error::FEATURE_UNAVAILABLE,
              "This session has no desktop to open files on."
            );
        }
        return detail::hand_to_system(owner, path, action);
    }
}

core::result<void> platform::open_with_default_program(window &owner, std::string_view path) {
    return open_checked(owner, path, detail::open_action::OPEN);
}

core::result<void> platform::open_folder(window &owner, std::string_view path) {
    return open_checked(owner, path, detail::open_action::OPEN_FOLDER);
}

core::result<void> platform::show_in_file_manager(window &owner, std::string_view path) {
    return open_checked(owner, path, detail::open_action::SHOW_IN_FOLDER);
}

core::process_detached_desc detail::opener_command(bool macos, std::string_view path, open_action action) {
    const bool show = action == open_action::SHOW_IN_FOLDER;
    core::process_detached_desc command = {};
    command.executable = macos ? "open" : "xdg-open";
    if (macos && show) {
        command.arguments.emplace_back("-R");
    }
    if (!macos && show) {
        command.arguments.push_back(opener_utf8_from_path(opener_path_from_utf8(path).parent_path()));
    } else {
        command.arguments.emplace_back(path);
    }
    return command;
}

bool detail::asks_for_program(u32 error) noexcept {
    return error == WIN32_NO_ASSOCIATION || error == WIN32_FILE_NOT_FOUND || error == WIN32_PATH_NOT_FOUND;
}

u32 detail::error_of_hresult(u32 result) noexcept {
    // A failure (the top bit) of the facility 7, Win32's: the error is in the low 16 bits.
    constexpr u32 WIN32_FAILURE = 0x8007'0000;
    constexpr u32 ERROR_BITS = 0xFFFF;
    return (result & ~ERROR_BITS) == WIN32_FAILURE ? result & ERROR_BITS : result;
}

std::string detail::missing_opener_message(std::string_view program, std::string_view path, open_action action) {
    if (action == open_action::SHOW_IN_FOLDER) {
        return std::format("The file manager could not be started ({} wasn't found).", program);
    }
    const std::string kind = opener_utf8_from_path(opener_path_from_utf8(path).extension());
    return std::format(
      "No program could be started for {} files ({} wasn't found).",
      kind.empty() ? "these" : kind,
      program
    );
}
