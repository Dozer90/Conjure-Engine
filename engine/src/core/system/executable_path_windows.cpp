#include "system_internal.h"

#include "conjure/core/types.h"

#include <Windows.h>

#include <algorithm>
#include <vector>

using namespace conjure;

namespace {

    // The longest path Windows accepts with long paths enabled (32767 wide characters plus the terminator).
    constexpr usize LONGEST_PATH = 32768;
}

std::filesystem::path conjure::core::detail::executable_file() {
    // GetModuleFileNameW truncates silently when the buffer is too small (it returns the buffer size), so the
    // buffer grows until the whole path fits.
    std::vector<wchar_t> buffer(MAX_PATH, L'\0');
    while (true) {
        const DWORD size = static_cast<DWORD>(buffer.size());
        const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), size);
        if (length == 0) {
            return {};
        }
        if (length < size) {
            return std::filesystem::path(buffer.data(), buffer.data() + length);
        }
        if (buffer.size() >= LONGEST_PATH) {
            return {};
        }
        buffer.assign(std::min(buffer.size() * 2, LONGEST_PATH), L'\0');
    }
}
