#include "core/foundation/console_output.h"

#include <unistd.h>

#include <cstdio>
#include <cstdlib>

bool conjure::core::detail::acquire_console_colour() noexcept {
    const char *setting = std::getenv("NO_COLOR");
    return setting == nullptr || *setting == '\0';
}

void conjure::core::detail::release_console_colour() noexcept {
    // No terminal mode is changed on POSIX.
}

bool conjure::core::detail::supports_console_colour(std::FILE *stream) noexcept {
    return isatty(fileno(stream)) != 0;
}
