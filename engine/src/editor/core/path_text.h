#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace conjure::editor::support {

    /// <summary>
    /// A native file name as UTF-8 with forward slashes for editor commands and diagnostics.
    /// </summary>
    [[nodiscard]] inline std::string shown_path(const std::filesystem::path &path) {
        const std::u8string text = path.generic_u8string();
        return std::string(text.begin(), text.end());
    }

    /// <summary>
    /// Decode a file argument as UTF-8 even on a host with another narrow code page.
    /// </summary>
    [[nodiscard]] inline std::filesystem::path path_from(std::string_view text) {
        return std::filesystem::path(std::u8string(text.begin(), text.end()));
    }
}
