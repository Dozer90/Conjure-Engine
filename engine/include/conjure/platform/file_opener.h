#pragma once

#include "conjure/core/api.h"
#include "conjure/core/result.h"

#include <string_view>

// Hands a file to the desktop: to the program the person set for its kind, or to the file manager. Windows asks the
// shell, on a thread with an apartment of its own while the window keeps answering; Linux runs xdg-open and macOS open,
// through core::process (an argument list, never a shell). Neither waits for the program that opens. Paths are absolute
// and UTF-8. Main thread only.
//
//   CONJURE_TRY(platform::open_with_default_program(window, "C:/games/Hollow/scripts/Swing.cs"));

namespace conjure::platform {

    class window;

    /// <summary>
    /// Opens the file with the program set for its kind. Windows shows its own choice of programs when none is set;
    /// what the person chooses there is not reported. INVALID_ARGUMENT for a path that is not absolute, NOT_FOUND when
    /// no file is there, FEATURE_UNAVAILABLE (platform) for a window of the null backend and where the desktop has
    /// nothing to open files with, IO_FAILURE when the system refuses. A program that fails after it started, or a
    /// failure inside xdg-open, is not reported.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<void> open_with_default_program(window &owner, std::string_view path);

    /// <summary>
    /// Opens the folder itself in the system's file manager. As open_with_default_program(), except it requires
    /// a directory and reports NOT_FOUND for a file or a missing folder.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<void> open_folder(window &owner, std::string_view path);

    /// <summary>
    /// Shows the file in the system's file manager: selected on Windows and macOS, its folder on Linux. Fails as
    /// open_with_default_program() does.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<void> show_in_file_manager(window &owner, std::string_view path);
}
