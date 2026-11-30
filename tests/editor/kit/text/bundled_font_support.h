#pragma once

#include <cstddef>
#include <filesystem>
#include <string_view>
#include <vector>

// The fonts the build installs next to the executables (third_party/CMakeLists.txt): Inter, Fira Code and JetBrains
// Mono in Regular, Medium and SemiBold, with each family's licence. The kit's text tests read them as the editor
// finds them, so a file the font loader or the code ligatures would refuse fails a test instead of surprising a user.

namespace editor_test {

    /// <summary>
    /// The font folder next to the running executable, as the editor finds it: the last of theme_applier's default
    /// font folders, engine_directory() / FONT_FOLDER_NAME.
    /// </summary>
    [[nodiscard]] std::filesystem::path bundled_font_folder();

    /// <summary>
    /// A bundled file: "<folder>/<stem>-<weight>.ttf" ("FiraCode", "Regular").
    /// </summary>
    [[nodiscard]] std::filesystem::path bundled_font_file(
      const std::filesystem::path &folder,
      std::string_view stem,
      std::string_view weight
    );

    /// <summary>
    /// The bytes of a file (REQUIREd to be readable).
    /// </summary>
    [[nodiscard]] std::vector<std::byte> read_file_bytes(const std::filesystem::path &path);
}
