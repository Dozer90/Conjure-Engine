#include "conjure/core/error.h"

#include <Windows.h>

#include <cstddef>
#include <format>
#include <string>
#include <system_error>

namespace {
    std::string message_utf8(const wchar_t *text, int length) {
        const int bytes = WideCharToMultiByte(CP_UTF8, 0, text, length, nullptr, 0, nullptr, nullptr);
        if (bytes <= 0) {
            return {};
        }
        std::string utf8(static_cast<std::size_t>(bytes), '\0');
        if (WideCharToMultiByte(CP_UTF8, 0, text, length, utf8.data(), bytes, nullptr, nullptr) != bytes) {
            return {};
        }
        return utf8;
    }
}

std::string conjure::core::system_error_message(const std::error_code &code) {
    // An errno or a custom category can use the same number for a completely different failure.
    if (code.category() != std::system_category()) {
        return code.message();
    }

    const DWORD number = static_cast<DWORD>(code.value());
    wchar_t *buffer = nullptr;
    const DWORD length = FormatMessageW(
      FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
      nullptr,
      number,
      MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
      reinterpret_cast<LPWSTR>(&buffer),
      0,
      nullptr
    );
    std::string message = {};
    if (buffer != nullptr) {
        message = message_utf8(buffer, static_cast<int>(length));
        LocalFree(buffer);
    }
    while (!message.empty() && (message.back() == '\r' || message.back() == '\n' || message.back() == ' ')) {
        message.pop_back();
    }
    if (message.empty()) {
        return std::format("Win32 error {}", number);
    }
    return message;
}
