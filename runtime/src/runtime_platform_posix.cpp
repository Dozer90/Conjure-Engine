// POSIX backend of runtime_platform.h (Linux and macOS): argv is already bytes the file system understands.
// A Linux launcher can send standard error to its journal, out of sight of the player.

#include "runtime_platform.h"

#include "conjure/core/platform_detect.h"
#include "conjure/core/process.h"

#include <cstdlib>
#include <fcntl.h>
#include <string>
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

void conjure::runtime::show_dependency_error(std::string_view title, std::string_view text) {
    if constexpr (CONJURE_PLATFORM_LINUX != 0) {
        const auto present = [](const char *name) {
            const char *value = std::getenv(name);
            return value != nullptr && *value != '\0';
        };
        if (isatty(STDERR_FILENO) != 0 || (!present("DISPLAY") && !present("WAYLAND_DISPLAY"))) {
            return;
        }
        // Let the message outlive the game without holding a launcher's pipes open. Use system paths,
        // never a shell or a program from the game's directory. The log remains if no helper is installed.
        const std::string heading(title);
        const std::string body(text);
        if (core::process::start_detached({
              .executable = "/usr/bin/zenity", .arguments = {"--error", "--title", heading, "--text", body},
            }).has_value()) {
            return;
        }
        if (core::process::start_detached({
              .executable = "/usr/bin/kdialog", .arguments = {"--title", heading, "--error", body},
            }).has_value()) {
            return;
        }
        (void) core::process::start_detached({
          .executable = "/usr/bin/notify-send", .arguments = {"--urgency=critical", heading, body},
        });
    }
}

void conjure::runtime::show_info_dialog(std::string_view title, std::string_view text) {
    static_cast<void>(title);
    static_cast<void>(text);
}
