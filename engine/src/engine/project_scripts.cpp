#include "conjure/engine/project_scripts.h"

#include "conjure/core/error.h"
#include "conjure/core/native_path.h"
#include "conjure/core/vfs/native_file_system.h"

#include <algorithm>
#include <format>
#include <iterator>
#include <string>
#include <system_error>
#include <utility>

namespace {
    using namespace conjure;

    constexpr std::string_view SCRIPTS_FOLDER_NAME = "scripts";
    constexpr std::string_view BUILD_FOLDER_NAME = "bin";
    constexpr std::string_view INTERMEDIATE_FOLDER_NAME = "obj";
    constexpr std::string_view GAME_ASSEMBLY_FILE_NAME = "Game.dll";
    constexpr std::string_view SCRIPT_EXTENSION = ".cs";

    [[nodiscard]] bool is_build_folder_name(const std::filesystem::path &name) {
        return name == std::filesystem::path(BUILD_FOLDER_NAME) ||
          name == std::filesystem::path(INTERMEDIATE_FOLDER_NAME);
    }

    /// <summary>
    /// A link to a script counts, as it does for MSBuild.
    /// </summary>
    [[nodiscard]] bool is_script_file(const core::vfs::native_entry &entry) {
        std::error_code ignored = {};
        return entry.path.extension() == std::filesystem::path(SCRIPT_EXTENSION) &&
          std::filesystem::is_regular_file(core::native_path(entry.path), ignored);
    }
}

std::filesystem::path conjure::engine::scripts_folder(const std::filesystem::path &projectRoot) {
    return projectRoot / std::filesystem::path(SCRIPTS_FOLDER_NAME);
}

std::filesystem::path conjure::engine::game_project_file(const std::filesystem::path &projectRoot) {
    return scripts_folder(projectRoot) / std::filesystem::path(GAME_PROJECT_FILE_NAME);
}

std::filesystem::path conjure::engine::script_build_folder(
  const std::filesystem::path &projectRoot,
  std::string_view configuration
) {
    return scripts_folder(projectRoot) / std::filesystem::path(BUILD_FOLDER_NAME) /
      std::filesystem::path(configuration);
}

std::filesystem::path conjure::engine::built_game_assembly(
  const std::filesystem::path &projectRoot,
  std::string_view configuration
) {
    return script_build_folder(projectRoot, configuration) / std::filesystem::path(GAME_ASSEMBLY_FILE_NAME);
}

bool conjure::engine::is_script_build_output(const std::filesystem::path &relative) {
    return std::distance(relative.begin(), relative.end()) > 1 && is_build_folder_name(*relative.begin());
}

core::result<std::vector<std::filesystem::path>> conjure::engine::find_scripts(
  const std::filesystem::path &folder,
  unreadable_folders unreadable
) {
    std::vector<std::filesystem::path> scripts = {};
    std::error_code ignored = {};
    if (!std::filesystem::is_directory(core::native_path(folder), ignored)) {
        return scripts;
    }

    std::vector<std::filesystem::path> open = {folder};
    while (!open.empty()) {
        const std::filesystem::path current = std::move(open.back());
        open.pop_back();
        const core::result<std::vector<core::vfs::native_entry>> entries = core::vfs::list_native_directory(current);
        if (!entries.has_value()) {
            if (unreadable == unreadable_folders::SKIP) {
                continue;
            }
            const std::u8string shown = folder.generic_u8string();
            return core::make_error(
              core::error_code::IO_FAILURE,
              std::format(
                "cannot list '{}': {}",
                std::string(shown.begin(), shown.end()),
                entries.get_error().message()
              )
            );
        }
        for (const core::vfs::native_entry &entry : entries.value()) {
            if (entry.kind == core::vfs::native_entry_kind::DIRECTORY) {
                if (current != folder || !is_build_folder_name(entry.path.filename())) {
                    open.push_back(entry.path);
                }
            } else if (is_script_file(entry)) {
                scripts.push_back(entry.path);
            }
        }
    }

    std::sort(scripts.begin(), scripts.end());
    return scripts;
}
