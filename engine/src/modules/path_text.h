#pragma once

#include <filesystem>
#include <string>

namespace conjure::modules::detail {

    /// <summary>
    /// A path for a message, as UTF-8 with '/'. generic_string() throws on Windows for a letter that the code page of
    /// the process does not have.
    /// </summary>
    [[nodiscard]] inline std::string path_text(const std::filesystem::path &path) {
        const std::u8string text = path.generic_u8string();
        return std::string(text.begin(), text.end());
    }
}
