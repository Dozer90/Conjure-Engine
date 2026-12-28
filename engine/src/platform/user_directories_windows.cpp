#include "conjure/platform/user_directories.h"
#include "platform/user_directories_internal.h"

#include "conjure/core/assert.h"
#include "conjure/core/jobs/main_thread.h"
#include "conjure/core/types.h"

#include <Windows.h>
#include <objbase.h>
#include <shlobj_core.h>

#include <filesystem>
#include <string>
#include <utility>

// Windows backend of user_directories.h: the environment is read through the wide API, so a user name outside the
// active code page survives into the path unchanged (docs/design/11_platform.md P16). The Documents folder is the
// shell's (shell32, part of Windows), which knows where a person moved it.

using namespace conjure;
using namespace conjure::platform;

namespace {

    /// <summary>
    /// True when 'text' is well-formed UTF-16: every high surrogate is followed by a low one and no low surrogate
    /// stands alone. A path made of anything else could not be converted to UTF-8 later.
    /// </summary>
    [[nodiscard]] bool is_well_formed_utf16(const std::wstring &text) noexcept {
        for (usize index = 0; index < text.size(); ++index) {
            const wchar_t unit = text[index];
            const bool high = unit >= 0xD800 && unit <= 0xDBFF;
            const bool low = unit >= 0xDC00 && unit <= 0xDFFF;
            if (low) {
                return false;
            }
            if (!high) {
                continue;
            }
            const bool pairFollows = index + 1 < text.size() && text[index + 1] >= 0xDC00 && text[index + 1] <= 0xDFFF;
            if (!pairFollows) {
                return false;
            }
            ++index;
        }
        return true;
    }

    /// <summary>
    /// The value of an environment variable as a path; empty when it is unset, empty or not well-formed UTF-16.
    /// </summary>
    [[nodiscard]] std::filesystem::path environment_path(const wchar_t *name) {
        std::wstring value(MAX_PATH, L'\0');
        // The first call reports the size needed when the buffer is too small; the variable may also grow between
        // the two calls, so the read repeats until it fits.
        for (u32 attempt = 0; attempt < 4; ++attempt) {
            const DWORD length = GetEnvironmentVariableW(name, value.data(), static_cast<DWORD>(value.size()));
            if (length == 0) {
                return {};
            }
            if (length < value.size()) {
                value.resize(length);
                if (!is_well_formed_utf16(value)) {
                    return {};
                }
                return std::filesystem::path(std::move(value));
            }
            value.resize(length);
        }
        return {};
    }

    /// <summary>
    /// The Documents folder as the shell knows it; empty when it names none or a path that is not well-formed UTF-16.
    /// </summary>
    [[nodiscard]] std::filesystem::path shell_documents() {
        PWSTR text = nullptr;
        const HRESULT found = SHGetKnownFolderPath(FOLDERID_Documents, KF_FLAG_DEFAULT, nullptr, &text);
        std::wstring folder = {};
        if (SUCCEEDED(found) && text != nullptr) {
            folder = text;
        }
        // Freed whether or not the call worked, as its documentation asks.
        CoTaskMemFree(text);
        return is_well_formed_utf16(folder) ? std::filesystem::path(std::move(folder)) : std::filesystem::path();
    }
}

core::result<std::filesystem::path> conjure::platform::user_config_directory() {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "user_config_directory must run on the main thread");
    detail::user_config_environment environment = {};
    environment.appData = environment_path(L"APPDATA");
    environment.userProfile = environment_path(L"USERPROFILE");
    return detail::resolve_user_config_directory(detail::user_config_convention::WINDOWS, environment);
}

core::result<std::filesystem::path> conjure::platform::user_documents_directory() {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "user_documents_directory must run on the main thread");
    detail::user_config_environment environment = {};
    environment.documents = shell_documents();
    environment.userProfile = environment_path(L"USERPROFILE");
    return detail::resolve_user_documents_directory(detail::user_config_convention::WINDOWS, environment);
}
