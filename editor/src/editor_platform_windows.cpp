// Windows backend of editor_platform.h: the wide command line converted to UTF-8, the standard-error and
// standard-output handles and MessageBoxW, as runtime/src/runtime_platform_windows.cpp has them for the runtime.

#include "editor_platform.h"

#include "conjure/core/string_utils.h"

#include <Windows.h>
#include <shellapi.h>

#include <cwchar>
#include <string>
#include <string_view>

namespace {

    [[nodiscard]] std::string utf8_of(std::wstring_view wide) {
        // wchar_t and char16_t are both UTF-16 code units here; the copy keeps the conversion free of casts.
        const std::u16string units(wide.begin(), wide.end());
        return conjure::core::str::from_utf16(units);
    }

    [[nodiscard]] std::wstring wide_of(std::string_view utf8) {
        const std::u16string units = conjure::core::str::to_utf16(utf8);
        return std::wstring(units.begin(), units.end());
    }

    /// <summary>
    /// True when the standard handle ('STD_ERROR_HANDLE' or 'STD_OUTPUT_HANDLE') leads somewhere.
    /// </summary>
    [[nodiscard]] bool has_standard_handle(DWORD which) {
        const HANDLE handle = GetStdHandle(which);
        if (handle == nullptr || handle == INVALID_HANDLE_VALUE) {
            return false;
        }
        // A GUI-subsystem process started from a terminal inherits a console handle without a console behind it;
        // GetFileType reports it as unknown, exactly like no handle at all.
        return GetFileType(handle) != FILE_TYPE_UNKNOWN;
    }

    void show_dialog(std::string_view title, std::string_view text, UINT icon) {
        const std::wstring wideTitle = wide_of(title);
        const std::wstring wideText = wide_of(text);
        MessageBoxW(nullptr, wideText.c_str(), wideTitle.c_str(), MB_OK | icon | MB_SETFOREGROUND | MB_TASKMODAL);
    }
}

std::vector<std::string> conjure::editor_app::utf8_arguments(int argc, char **argv) {
    std::vector<std::string> arguments = {};
    int count = 0;
    LPWSTR *wide = CommandLineToArgvW(GetCommandLineW(), &count);
    if (wide == nullptr) {
        // Out of memory or no command line at all: the narrow arguments are all there is.
        for (int index = 1; index < argc; ++index) {
            arguments.emplace_back(argv[index]);
        }
        return arguments;
    }
    arguments.reserve(count > 1 ? static_cast<size_t>(count) - 1 : 0);
    for (int index = 1; index < count; ++index) {
        arguments.push_back(utf8_of(std::wstring_view(wide[index], std::wcslen(wide[index]))));
    }
    LocalFree(wide);
    return arguments;
}

bool conjure::editor_app::has_standard_error() {
    return has_standard_handle(STD_ERROR_HANDLE);
}

bool conjure::editor_app::has_standard_output() {
    return has_standard_handle(STD_OUTPUT_HANDLE);
}

void conjure::editor_app::show_error_dialog(std::string_view title, std::string_view text) {
    show_dialog(title, text, MB_ICONERROR);
}

void conjure::editor_app::show_info_dialog(std::string_view title, std::string_view text) {
    show_dialog(title, text, MB_ICONINFORMATION);
}
