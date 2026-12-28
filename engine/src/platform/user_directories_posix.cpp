#include "conjure/platform/user_directories.h"
#include "platform/user_directories_internal.h"

#include "conjure/core/assert.h"
#include "conjure/core/jobs/main_thread.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/types.h"

#include <pwd.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

// POSIX backend of user_directories.h (Linux and macOS; docs/design/11_platform.md P16). Paths are the bytes the
// environment and the user database hold, which is what the file system expects; nothing is transcoded. macOS
// differs only in the convention, which ignores XDG_CONFIG_HOME.

using namespace conjure;
using namespace conjure::platform;

namespace {
#if CONJURE_PLATFORM_MACOS
    constexpr detail::user_config_convention CONVENTION = detail::user_config_convention::MACOS;
#else
    constexpr detail::user_config_convention CONVENTION = detail::user_config_convention::XDG;
#endif

    /// <summary>
    /// The value of an environment variable as a path; empty when it is unset.
    /// </summary>
    [[nodiscard]] std::filesystem::path environment_path(const char *name) {
        const char *value = std::getenv(name);
        if (value == nullptr) {
            return {};
        }
        return std::filesystem::path(std::string(value));
    }

    /// <summary>
    /// The home folder the user database names for the real user id; empty when there is no entry.
    /// </summary>
    [[nodiscard]] std::filesystem::path account_home() {
        const long suggested = sysconf(_SC_GETPW_R_SIZE_MAX);
        std::vector<char> buffer(suggested > 0 ? static_cast<usize>(suggested) : usize{16384}, '\0');
        // ERANGE asks for a larger buffer; anything else (no entry, an I/O error of the name service) means no
        // answer.
        for (u32 attempt = 0; attempt < 4; ++attempt) {
            passwd entry = {};
            passwd *found = nullptr;
            const int status = getpwuid_r(getuid(), &entry, buffer.data(), buffer.size(), &found);
            if (status == ERANGE) {
                buffer.resize(buffer.size() * 2);
                continue;
            }
            if (status != 0 || found == nullptr || found->pw_dir == nullptr) {
                return {};
            }
            return std::filesystem::path(std::string(found->pw_dir));
        }
        return {};
    }

    /// <summary>
    /// The values the rules read, from the environment and, only when it is needed, the user database.
    /// </summary>
    [[nodiscard]] detail::user_config_environment read_environment() {
        detail::user_config_environment environment = {};
        if constexpr (CONVENTION == detail::user_config_convention::XDG) {
            environment.xdgConfigHome = environment_path("XDG_CONFIG_HOME");
        }
        environment.home = environment_path("HOME");
        // The user database is only asked when HOME cannot be used (a service started without it, a relative value):
        // a lookup may go to a network name service.
        if (!detail::is_absolute_for(CONVENTION, environment.home)) {
            environment.accountHome = account_home();
        }
        return environment;
    }
}

core::result<std::filesystem::path> conjure::platform::user_config_directory() {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "user_config_directory must run on the main thread");
    return detail::resolve_user_config_directory(CONVENTION, read_environment());
}

core::result<std::filesystem::path> conjure::platform::user_documents_directory() {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "user_documents_directory must run on the main thread");
    return detail::resolve_user_documents_directory(CONVENTION, read_environment());
}
