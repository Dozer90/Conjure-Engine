// POSIX backend of runtime_platform.h (Linux and macOS): argv is already bytes the file system understands,
// standard error and standard output are probed with fcntl, and there is no dialog (the text is on the standard
// streams, which a desktop launcher captures in its journal).

#include "runtime_platform.h"

#include "conjure/core/platform_detect.h"

#include <cstdlib>
#include <fcntl.h>
#include <unistd.h>


std::filesystem::path conjure::runtime::player_state_directory() {
    const auto absolute = [](const char *key) {
        const char *value = std::getenv(key);
        return value != nullptr && value[0] == '/' ? std::filesystem::path(value) : std::filesystem::path();
    };
    const auto home = absolute("HOME");
    if constexpr (CONJURE_PLATFORM_MACOS != 0) {
        return home.empty() ? home : home / "Library/Application Support/Conjure";
    }
    const auto state = absolute("XDG_STATE_HOME");
    if (!state.empty()) {
        return state / "conjure";
    }
    return home.empty() ? home : home / ".local/state/conjure";
}

std::vector<std::string> conjure::runtime::utf8_arguments(int argc, char **argv) {
    std::vector<std::string> arguments = {};
    arguments.reserve(argc > 1 ? static_cast<size_t>(argc) - 1 : 0);
    for (int index = 1; index < argc; ++index) {
        arguments.emplace_back(argv[index]);
    }
    return arguments;
}

bool conjure::runtime::has_standard_error() {
    return fcntl(STDERR_FILENO, F_GETFD) != -1;
}

bool conjure::runtime::has_standard_output() {
    return fcntl(STDOUT_FILENO, F_GETFD) != -1;
}

void conjure::runtime::show_error_dialog(std::string_view title, std::string_view text) {
    static_cast<void>(title);
    static_cast<void>(text);
}

void conjure::runtime::show_info_dialog(std::string_view title, std::string_view text) {
    static_cast<void>(title);
    static_cast<void>(text);
}
