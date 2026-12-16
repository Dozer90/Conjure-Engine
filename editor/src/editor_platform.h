#pragma once

#include <string>
#include <string_view>
#include <vector>

// The platform-specific pieces of conjure_editor (docs/CONVENTIONS.md 3: platform code lives in backend files,
// chosen by editor/CMakeLists.txt the way runtime/CMakeLists.txt picks runtime_platform_*.cpp): the process
// arguments as UTF-8, so a project directory or command file outside the legacy code page reaches the editor intact,
// and what main.cpp needs to report to a GUI editor's user (04_editor.md D29: on Windows conjure_editor is a GUI
// program, which a shortcut starts without a console): whether anything reads standard error or standard output,
// and the error and information boxes that stand in for them.

namespace conjure::editor_app {

    /// <summary>
    /// The arguments after the program name, as UTF-8. Windows re-reads the wide command line
    /// (GetCommandLineW + CommandLineToArgvW) and converts it with core::str::from_utf16, so a path outside the
    /// active code page survives; POSIX passes the bytes of argv through unchanged.
    /// </summary>
    [[nodiscard]] std::vector<std::string> utf8_arguments(int argc, char **argv);

    /// <summary>
    /// True when something reads standard error: a console, a pipe or a redirected file. The Windows GUI editor
    /// started from a shortcut, or from a terminal without redirection, has none.
    /// </summary>
    [[nodiscard]] bool has_standard_error();

    /// <summary>
    /// True when something reads standard output: a console, a pipe or a redirected file. The Windows GUI editor
    /// started from a shortcut, or from a terminal without redirection, has none.
    /// </summary>
    [[nodiscard]] bool has_standard_output();

    /// <summary>
    /// Shows a modal error box where the platform has one (Windows: MessageBoxW); a no-op elsewhere.
    /// </summary>
    void show_error_dialog(std::string_view title, std::string_view text);

    /// <summary>
    /// Shows a modal information box where the platform has one (Windows: MessageBoxW); a no-op elsewhere.
    /// </summary>
    void show_info_dialog(std::string_view title, std::string_view text);
}
