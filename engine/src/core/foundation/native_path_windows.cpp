// Windows backend of native_path.h.

#include "conjure/core/native_path.h"

#include <string>
#include <string_view>
#include <system_error>
#include <utility>

using namespace conjure;

namespace {
    constexpr std::wstring_view EXTENDED_PREFIX = L"\\\\?\\";
    constexpr std::wstring_view EXTENDED_UNC_PREFIX = L"\\\\?\\UNC\\";
    constexpr std::wstring_view DEVICE_PREFIX = L"\\\\.\\";
    constexpr std::wstring_view NT_PREFIX = L"\\??\\";
    constexpr std::wstring_view UNC_PREFIX = L"\\\\";

    // The forms Windows takes literally, without completing or normalising them. Only the backslash
    // spellings: "//?/" is an ordinary device path that Win32 normalises like any other (absolute()
    // turns it into the backslash form, which absolute_or_literal() then recognises).
    usize literal_prefix_length(std::wstring_view text) noexcept {
        if (text.starts_with(EXTENDED_PREFIX)) {
            return EXTENDED_PREFIX.size();
        }
        if (text.starts_with(DEVICE_PREFIX)) {
            return DEVICE_PREFIX.size();
        }
        if (text.starts_with(NT_PREFIX)) {
            return NT_PREFIX.size();
        }
        return 0;
    }

    // "C:\..." or "C:/...": the drive letter, the colon and a separator.
    bool starts_at_drive_root(std::wstring_view text) noexcept {
        if (text.size() < 3 || text[1] != L':' || (text[2] != L'\\' && text[2] != L'/')) {
            return false;
        }
        const wchar_t letter = text[0];
        return (letter >= L'A' && letter <= L'Z') || (letter >= L'a' && letter <= L'z');
    }

    // Normalises the part after the prefix on its own. There "C:" (or "UNC") is the first element and a
    // root of its own, so a ".." cannot remove it; behind the standard library's root name "\\?" it would
    // be an ordinary element that a ".." folds away.
    std::filesystem::path normalise_literal(std::wstring_view text, usize prefixLength) {
        const std::filesystem::path rest = std::filesystem::path(text.substr(prefixLength)).lexically_normal();
        std::wstring normalised(text.substr(0, prefixLength));
        normalised.append(rest.native());
        return std::filesystem::path(std::move(normalised)).make_preferred();
    }

    // The absolute, normalised usual form; empty when the path cannot be made absolute.
    std::filesystem::path absolute_usual(const std::filesystem::path &path) {
        std::error_code failure = {};
        const std::filesystem::path absolute = std::filesystem::absolute(path, failure);
        if (failure) {
            return {};
        }
        return absolute.lexically_normal().make_preferred();
    }

    // Only a "\\server\share\..." start takes the UNC form; a literal form never reaches here.
    std::filesystem::path to_extended(const std::filesystem::path &usual) {
        const std::wstring &text = usual.native();
        std::wstring extended = {};
        if (text.starts_with(UNC_PREFIX)) {
            extended.append(EXTENDED_UNC_PREFIX);
            extended.append(text.substr(UNC_PREFIX.size()));
        } else {
            extended.append(EXTENDED_PREFIX);
            extended.append(text);
        }
        return std::filesystem::path(std::move(extended));
    }

    // A path that is, or that absolute() completes to, a literal form is used as it is after normalising:
    // prefixing it again would make "\\?\UNC\?\C:\..." of "//?/C:/...".
    struct absolute_form {
        std::filesystem::path path = {};
        bool literal = false;
    };

    absolute_form absolute_or_literal(const std::filesystem::path &path) {
        const usize givenPrefixLength = literal_prefix_length(path.native());
        if (givenPrefixLength != 0) {
            return {normalise_literal(path.native(), givenPrefixLength), true};
        }
        std::filesystem::path usual = absolute_usual(path);
        const bool literal = literal_prefix_length(usual.native()) != 0;
        return {std::move(usual), literal};
    }
}

std::filesystem::path conjure::core::native_path(const std::filesystem::path &path) {
    // A path that starts at a drive's root is absolute already and gets no longer by being normalised: the usual
    // case, answered without asking the system.
    const bool isShort = path.native().size() < EXTENDED_PATH_THRESHOLD;
    if (path.empty() || (isShort && starts_at_drive_root(path.native()))) {
        return path;
    }
    const absolute_form form = absolute_or_literal(path);
    if (form.literal) {
        return form.path;
    }
    if (form.path.empty() || (isShort && form.path.native().size() < EXTENDED_PATH_THRESHOLD)) {
        return path;
    }
    return to_extended(form.path);
}

std::filesystem::path conjure::core::native_walk_root(const std::filesystem::path &path) {
    if (path.empty()) {
        return path;
    }
    const absolute_form form = absolute_or_literal(path);
    if (form.literal) {
        return form.path;
    }
    if (form.path.empty()) {
        return path;
    }
    return to_extended(form.path);
}

std::filesystem::path conjure::core::display_path(const std::filesystem::path &path) {
    const std::wstring_view text = path.native();
    if (text.starts_with(EXTENDED_UNC_PREFIX)) {
        std::wstring usual(UNC_PREFIX);
        usual.append(text.substr(EXTENDED_UNC_PREFIX.size()));
        return std::filesystem::path(std::move(usual));
    }
    if (text.starts_with(EXTENDED_PREFIX) && starts_at_drive_root(text.substr(EXTENDED_PREFIX.size()))) {
        return std::filesystem::path(text.substr(EXTENDED_PREFIX.size()));
    }
    return path;
}
