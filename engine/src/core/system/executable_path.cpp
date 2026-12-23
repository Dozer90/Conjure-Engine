#include "conjure/core/executable_path.h"

#include "system_internal.h"

#include "conjure/core/log.h"

#include <system_error>

using namespace conjure;

std::filesystem::path conjure::core::executable_directory() {
    const std::filesystem::path executable = core::detail::executable_file();
    if (executable.empty()) {
        std::error_code ignored = {};
        const std::filesystem::path current = std::filesystem::current_path(ignored);
        CONJURE_LOG_WARN(
          LOG_CORE,
          "could not determine the executable's directory; using the current directory '{}'",
          core::detail::path_to_utf8(current)
        );
        return current;
    }
    return executable.parent_path();
}
