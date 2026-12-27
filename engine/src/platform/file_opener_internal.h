#pragma once

// The parts of file_opener.h below its three functions: the backend's half (file_opener_windows.cpp,
// file_opener_posix.cpp) and the plain functions the tests check on every host. Private to engine/src/platform.

#include "conjure/core/process.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <string>
#include <string_view>

namespace conjure::platform {
    class window;
}

namespace conjure::platform::detail {

    enum class open_action : u8 {
        OPEN = 0,           // with the program set for the file's kind
        SHOW_IN_FOLDER,     // in the file manager
        OPEN_FOLDER         // the directory itself, never a program with the same stem
    };

    /// <summary>
    /// The backend's half, for a real window and an absolute path with a file or directory at it.
    /// </summary>
    [[nodiscard]] core::result<void> hand_to_system(window &owner, std::string_view path, open_action action);

    /// <summary>
    /// The program that opens or shows 'path' on macOS (open) or on another POSIX desktop (xdg-open), with its
    /// arguments. xdg-open cannot select a file, so it is given the file's folder.
    /// </summary>
    [[nodiscard]] core::process_detached_desc opener_command(bool macos, std::string_view path, open_action action);

    // The Win32 errors of asks_for_program(), here without Windows.h; file_opener_windows.cpp checks the numbers.
    inline constexpr u32 WIN32_FILE_NOT_FOUND = 2;
    inline constexpr u32 WIN32_PATH_NOT_FOUND = 3;
    inline constexpr u32 WIN32_NO_ASSOCIATION = 1155;

    /// <summary>
    /// True for an error of Windows' "open" that lets the person choose a program instead: none is set for this kind of
    /// file, or the one set is gone (uninstalled). The file itself is known to be there, so "not found" is the program.
    /// </summary>
    [[nodiscard]] bool asks_for_program(u32 error) noexcept;

    /// <summary>
    /// The Win32 error inside an HRESULT that carries one (0x80070005 is 5, access denied); any other as it is. The
    /// system has a text for both.
    /// </summary>
    [[nodiscard]] u32 error_of_hresult(u32 result) noexcept;

    /// <summary>
    /// What the person is told when 'program' is not installed: "No program could be started for .cs files (xdg-open
    /// wasn't found)."
    /// </summary>
    [[nodiscard]] std::string missing_opener_message(
      std::string_view program,
      std::string_view path,
      open_action action
    );
}
