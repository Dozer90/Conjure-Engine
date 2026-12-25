#pragma once

#include "conjure/core/api.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/core/vfs/native_file_system.h"

#include <filesystem>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

// Where a project keeps its C# scripts, the project file that compiles them and the assembly that build writes. The
// editor's script commands, ui.generate and the export all ask here, so a folder name stands in one place.
//
// Also what a build of the scripts was made from. The note build.json beside the assembly holds a hash of every input,
// and comparing it with the files of now says whether the assembly still belongs to them. No file time makes a build
// current.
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

    /*=======================================================================*/
    // The MSBuild file a build of the scripts imports

    /// <summary>
    /// The text of the MSBuild file Conjure imports into the managed projects it builds, through the property
    /// CustomAfterMicrosoftCommonTargets. It does two things, each only when asked.
    ///
    /// With DeterministicSourcePaths, as in the CI build of an export, it adds the source roots MSBuild lacks, so the
    /// paths the compiler records are mapped to /_/, /_1/, ...: the project's folder when source control gives no
    /// root, and always the intermediate folder. A source outside both keeps its path.
    ///
    /// With the property ConjureAssetsDir, the project's assets folder, it checks the scripts of a game. A C# file from
    /// anywhere else stops the build with CONJURE001 before the compiler runs, or after it when a target adds the file
    /// that late; a reference to another C# project stops it with CONJURE002. Each error names the file and the project
    /// file that adds it, and the earlier build stays as it is. The files the .NET SDK writes itself are left alone,
    /// but not the C# files it takes out of a NuGet package. The compiler then runs in every build, and the property
    /// ConjureBuildList names the file that takes the list read_script_build_list() reads.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view managed_build_targets() noexcept;

    /// <summary>
    /// Writes managed_build_targets() to 'file', with its missing folders. A file that holds just that text is not
    /// written again. The errors are those of core::vfs::write_native_file_atomic.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<void> write_managed_build_targets(const std::filesystem::path &file);

    /// <summary>
    /// What a build that passed the check was made from.
    /// </summary>
    struct script_build_list {
        std::vector<std::filesystem::path> scripts = {};        // what the compiler got, without the SDK's own files
        // Every DLL the build used and the DLLs those need, and the EmbeddedResource, AdditionalFiles and Analyzer
        // items in the project's folder. What the framework or a NuGet package brings is left out, and so is a DLL
        // the build looked for and did not find.
        std::vector<std::filesystem::path> references = {};
    };

    /// <summary>
    /// Reads the file the property ConjureBuildList named. Delete that file before a build: one that fails before the
    /// check, while it restores packages or on a broken project file, leaves the list of the build before. NOT_FOUND
    /// (core) without a file, PARSE_FAILURE (core) for a line that is neither a script nor a reference.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<script_build_list> read_script_build_list(
      const std::filesystem::path &file
    );

    /*=======================================================================*/
    // Whether a build still belongs to the files

    /// <summary>
    /// One file a build depends on, with the 64-bit FNV-1a hash of its bytes (core::hash::fnv1a64). For a script this
    /// is also the sourceHash of its record in the asset database.
    /// </summary>
    struct script_build_input {
        std::filesystem::path path = {};
        u64 hash = 0;
        // The file's state right before it was hashed, for write_script_build_note(). Nothing when the system could
        // not tell it.
        std::optional<core::vfs::native_file_identity> state = std::nullopt;
    };

    /// <summary>
    /// Everything a build of the scripts depends on. Take the scripts and project files before the build starts, and
    /// the references with hash_noted_references() before it and hash_used_references() after it.
    /// </summary>
    struct script_build_inputs {
        std::vector<script_build_input> scripts = {};
        std::vector<script_build_input> projectFiles = {};      // of find_script_project_files()
        std::vector<script_build_input> references = {};        // of read_script_build_list()
    };

    /// <summary>
    /// The files with their hashes, in the same order. IO_FAILURE (core) naming the first that cannot be read.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<std::vector<script_build_input>> hash_script_build_inputs(
      std::span<const std::filesystem::path> files
    );

    /// <summary>
    /// The files besides the scripts that MSBuild and NuGet read for game_project_file(), as far as they exist: the
    /// project file and its .user file; and in its folder and every folder above it Directory.Build.props, .targets
    /// and .rsp, Directory.Packages.props, NuGet.config, packages.lock.json and global.json. A file those import by a
    /// line of their own is not among them. 'projectRoot' is absolute.
    /// </summary>
    [[nodiscard]] CONJURE_API std::vector<std::filesystem::path> find_script_project_files(
      const std::filesystem::path &projectRoot
    );

    /// <summary>
    /// The references the note beside 'assembly' names, hashed as they are now. Call it before the next build, which
    /// most likely uses the same ones. One that cannot be read is left out; empty without a note.
    /// </summary>
    [[nodiscard]] CONJURE_API std::vector<script_build_input> hash_noted_references(
      const std::filesystem::path &projectRoot,
      const std::filesystem::path &assembly
    );

    /// <summary>
    /// The references of a build that ended, in the order of 'used' (script_build_list::references). One in 'before',
    /// which hash_noted_references() gave when the build started, is taken from there. The others are hashed now, so a
    /// change to one of them while the build ran is not noticed. IO_FAILURE (core) naming the first that cannot be
    /// read.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<std::vector<script_build_input>> hash_used_references(
      std::span<const std::filesystem::path> used,
      std::span<const script_build_input> before
    );

    /// <summary>
    /// Writes the note build.json beside the assembly a build just wrote: the assembly's hash and 'inputs'. Paths below
    /// 'projectRoot' are written relative to it, so a project keeps its build when its folder is moved.
    /// INVALID_STATE (core) naming the first input whose file is not in the state it was hashed in, even when its
    /// text is back: the build may have read another one. Then no note is written, so nothing calls that build current.
    /// IO_FAILURE (core) when the assembly cannot be read or the note cannot be written.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<void> write_script_build_note(
      const std::filesystem::path &projectRoot,
      const std::filesystem::path &assembly,
      const script_build_inputs &inputs
    );

    /// <summary>
    /// How the files of now differ from those a build was made from.
    /// </summary>
    struct CONJURE_API script_build_changes {
        bool hasNote = false;           // false: no note that can be read, so nothing is known about the build
        bool assemblyChanged = false;   // the assembly is gone or is not the one the note was written for
        std::vector<std::filesystem::path> changed = {};
        std::vector<std::filesystem::path> added = {};
        std::vector<std::filesystem::path> removed = {};

        /// <summary>
        /// True when the assembly is what a build of the files of now would give.
        /// </summary>
        [[nodiscard]] bool is_current() const noexcept;
    };

    /// <summary>
    /// Compares the note beside 'assembly' with 'scripts', which are the project's scripts of now, and with the project
    /// files and references on disk. 'managedFolder' holds the SDK in use (application::managed_directory()): the
    /// Conjure.Managed.dll and Conjure.Ui.dll there are compared with those of the build, wherever that one took them
    /// from, unless they lie in the project. An input that cannot be read counts as changed. Each list is sorted. Not
    /// noticed before the next build: a DLL that a wildcard in the project file would newly match, and one that was
    /// missing and is there now.
    /// </summary>
    [[nodiscard]] CONJURE_API script_build_changes compare_script_build(
      const std::filesystem::path &projectRoot,
      const std::filesystem::path &assembly,
      std::span<const script_build_input> scripts,
      const std::filesystem::path &managedFolder
    );
}
