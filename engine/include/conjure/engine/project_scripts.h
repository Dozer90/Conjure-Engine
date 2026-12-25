#pragma once

#include "conjure/core/api.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <filesystem>
#include <string_view>
#include <vector>

// Where a project keeps its C# scripts, the project file that compiles them and the assembly that build writes. The
// editor's script commands, ui.generate and the export all ask here, so a folder name stands in one place.
//
//   const std::filesystem::path file = engine::game_project_file(project.root_directory());
//   CONJURE_TRY_ASSIGN(const auto scripts, engine::find_scripts(engine::scripts_folder(project.root_directory())));

namespace conjure::engine {

    /// <summary>
    /// The name of the project file dotnet compiles a game's scripts with.
    /// </summary>
    inline constexpr std::string_view GAME_PROJECT_FILE_NAME = "Game.csproj";

    /// <summary>
    /// The folder of a project's scripts, which is also the folder dotnet runs in.
    /// </summary>
    [[nodiscard]] CONJURE_API std::filesystem::path scripts_folder(const std::filesystem::path &projectRoot);

    /// <summary>
    /// The project file of a project's scripts. It need not exist: a project without scripts has none.
    /// </summary>
    [[nodiscard]] CONJURE_API std::filesystem::path game_project_file(const std::filesystem::path &projectRoot);

    /// <summary>
    /// The folder script.compile has dotnet put the build of 'configuration' in ("Debug"). 'configuration' is a plain
    /// name without separators.
    /// </summary>
    [[nodiscard]] CONJURE_API std::filesystem::path script_build_folder(
      const std::filesystem::path &projectRoot,
      std::string_view configuration
    );

    /// <summary>
    /// The assembly in script_build_folder(). It need not exist.
    /// </summary>
    [[nodiscard]] CONJURE_API std::filesystem::path built_game_assembly(
      const std::filesystem::path &projectRoot,
      std::string_view configuration
    );

    /// <summary>
    /// True for a path relative to the scripts folder that lies inside one of MSBuild's own folders there, bin/ and
    /// obj/ at the top. The project file leaves both out of its compile glob, so a source in them is no script.
    /// </summary>
    [[nodiscard]] CONJURE_API bool is_script_build_output(const std::filesystem::path &relative);

    /// <summary>
    /// What find_scripts() does about a folder it may not list.
    /// </summary>
    enum class unreadable_folders : u8 {
        REFUSE,     // fails: the list would be missing scripts without saying so
        SKIP,       // leaves the folder out
    };

    /// <summary>
    /// Every .cs file below 'folder', sorted and spelled below 'folder' as it was given, without what
    /// is_script_build_output() names. The ending is matched in lower case only, as MSBuild's glob does on Linux, and
    /// a link to a folder is not followed. Empty when there is no such folder. IO_FAILURE (core) naming
    /// 'folder' and the folder below it that cannot be listed.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<std::vector<std::filesystem::path>> find_scripts(
      const std::filesystem::path &folder,
      unreadable_folders unreadable = unreadable_folders::REFUSE
    );
}
