#include "system_internal.h"

#include "conjure/core/platform_detect.h"
#include "conjure/core/types.h"

#if CONJURE_PLATFORM_MACOS
    #include <mach-o/dyld.h>
#else
    #include <unistd.h>
#endif

#include <algorithm>
#include <string>
#include <vector>

using namespace conjure;

#if CONJURE_PLATFORM_MACOS
std::filesystem::path conjure::core::detail::executable_file() {
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::vector<char> buffer(size + 1, '\0');
    if (size == 0 || _NSGetExecutablePath(buffer.data(), &size) != 0) {
        return {};
    }
    return std::filesystem::path(buffer.data());
}
#else
namespace {

    // A generous ceiling for /proc/self/exe; PATH_MAX is 4096, but a link target is not bound by it.
    constexpr usize LONGEST_PATH = 65536;
}

std::filesystem::path conjure::core::detail::executable_file() {
    // readlink fills at most the buffer and does not say whether it truncated: a result that fills the
    // buffer is retried with a larger one.
    std::vector<char> buffer(4096, '\0');
    while (true) {
        const ssize_t length = readlink("/proc/self/exe", buffer.data(), buffer.size());
        if (length <= 0) {
            return {};
        }
        if (static_cast<usize>(length) < buffer.size()) {
            return std::filesystem::path(std::string(buffer.data(), static_cast<usize>(length)));
        }
        if (buffer.size() >= LONGEST_PATH) {
            return {};
        }
        buffer.assign(std::min(buffer.size() * 2, LONGEST_PATH), '\0');
    }
}
#endif
