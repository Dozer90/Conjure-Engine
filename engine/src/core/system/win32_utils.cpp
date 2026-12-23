#include "core/system/win32_utils.h"

#include <Windows.h>

#include <system_error>

using namespace conjure::core;

/*===========================================================================*/
/*===========================================================================*/
// Text conversion

std::wstring conjure::core::detail::to_wide(std::string_view utf8) {
    if (utf8.empty()) {
        return {};
    }

    const int length = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (length <= 0) {
        return {};
    }

    std::wstring wide(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), length);
    return wide;
}


/*===========================================================================*/
/*===========================================================================*/
// Errors

std::string conjure::core::detail::win32_error_message(unsigned long code) {
    return system_error_message(std::error_code(static_cast<int>(code), std::system_category()));
}

error_code conjure::core::detail::error_code_from_win32(unsigned long code) noexcept {
    switch (code) {
        case ERROR_FILE_NOT_FOUND:
        case ERROR_PATH_NOT_FOUND:
        case ERROR_MOD_NOT_FOUND:
        case ERROR_DIRECTORY: {
            return error_code::NOT_FOUND;
        }
        case ERROR_ACCESS_DENIED: {
            return error_code::PERMISSION_DENIED;
        }
        default: {
            return error_code::BACKEND_FAILURE;
        }
    }
}
