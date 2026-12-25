#pragma once

#include "conjure/assets/asset_types.h"
#include "conjure/core/api.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/core/vfs/native_file_system.h"

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Where a project keeps its C# scripts, the project file that compiles them and the assembly that build writes. The
// editor's script commands, ui.generate and the export all ask here, so a folder name stands in one place.
//
//   <project>/Game.csproj                  compiles every script below the assets folder
//   <project>/assets/any folder/Swing.cs   a script, an asset like any other
//   <project>/.conjure/scripts/            what a build writes; not committed
//
// A script is a C# file the asset database lists in the project's assets. Everything that shows, compiles or exports
// scripts takes that one list.
//
// Also what a build of the scripts was made from. The note build.json beside the assembly holds a hash of every input,
// and comparing it with the files of now says whether the assembly still belongs to them. No file time makes a build
// current.
//
//   const std::filesystem::path file = engine::game_project_file(project.root_directory());
//   const std::vector<engine::project_script> scripts =
//     engine::find_project_scripts(database, project.assets_directory());

namespace conjure::assets {
    class asset_database;
}

namespace conjure::engine {

    /// <summary>
    /// The name of the project file dotnet compiles a game's scripts with.
    /// </summary>
    inline constexpr std::string_view GAME_PROJECT_FILE_NAME = "Game.csproj";

    /// <summary>
    /// The project's assets folder relative to its own, with forward slashes ("assets"). 'assetsRoot' is what
    /// project.json names, relative or absolute. INVALID_STATE (core) naming it when that is not a folder inside the
    /// project's folder: the project file could not name the scripts there.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<std::string> script_assets_folder(
      const std::filesystem::path &projectRoot,
      const std::filesystem::path &assetsRoot
    );

    /// <summary>
    /// The folder new scripts go to when nothing names another: scripts/ in the project's assets folder.
    /// </summary>
    [[nodiscard]] CONJURE_API std::filesystem::path default_scripts_folder(
      const std::filesystem::path &assetsDirectory
    );

    /// <summary>
    /// The folder beside project.json that held the scripts before they were assets. Nothing in it is compiled.
    /// </summary>
    [[nodiscard]] CONJURE_API std::filesystem::path old_scripts_folder(const std::filesystem::path &projectRoot);

    /// <summary>
    /// The project file of a project's scripts. It need not exist: a project without scripts has none.
    /// </summary>
    [[nodiscard]] CONJURE_API std::filesystem::path game_project_file(const std::filesystem::path &projectRoot);

    /// <summary>
    /// The text of a new project file that compiles the scripts below 'assetsFolder' (script_assets_folder()):
    /// managed/Conjure.Templates/Game/Game.csproj with that folder's name.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string game_project_text(std::string_view assetsFolder);

    /// <summary>
    /// Writes game_project_text() to game_project_file() unless something of that name is there; true when it wrote
    /// the file. The errors are those of core::vfs::write_native_file_atomic.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<bool> write_missing_game_project(
      const std::filesystem::path &projectRoot,
      std::string_view assetsFolder
    );

    /// <summary>
    /// The folder a build of the scripts writes into, with its intermediate files in obj/ there: .conjure/scripts in
    /// the project's folder.
    /// </summary>
    [[nodiscard]] CONJURE_API std::filesystem::path script_artifacts_folder(const std::filesystem::path &projectRoot);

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
    /// Writes Conjure.props into script_artifacts_folder(), which the project file imports: it names the folder of
    /// Conjure's DLLs for an IDE or a build by hand. A file that holds just that text is not written again.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<void> write_script_build_props(
      const std::filesystem::path &projectRoot,
      const std::filesystem::path &managedDirectory
    );

    /*=======================================================================*/
    // The scripts

    /// <summary>
    /// What a build does with a script, as far as its place and name decide.
    /// </summary>
    enum class script_use : u8 {
        COMPILED,
        IN_BUILD_FOLDER,            // in a folder named bin or obj, where MSBuild writes its output
        ENDING_NOT_LOWER_CASE,      // .CS and the like, which MSBuild does not match except on Windows
    };

    /// <summary>
    /// One C# file in the project's assets.
    /// </summary>
    struct project_script {
        assets::asset_id id = {};
        std::string assetPath = {};             // assets://scripts/Swing.cs
        std::filesystem::path file = {};        // below the assets folder as the caller spelled it
        // Of its bytes when the asset database last read it. The database reads no script whose .meta is damaged or
        // carries another asset's uuid: for one of those, of the bytes there now. 0 when it cannot be read.
        u64 hash = 0;
        script_use use = script_use::COMPILED;
    };

    /// <summary>
    /// Every file ending in .cs, in any letter case, that 'database' lists in the mount assets:// and has not lost,
    /// sorted by asset path. 'assetsDirectory' is the folder of that mount. Reads only the files the database has no
    /// hash of.
    /// </summary>
    [[nodiscard]] CONJURE_API std::vector<project_script> find_project_scripts(
      const assets::asset_database &database,
      const std::filesystem::path &assetsDirectory
    );

    /// <summary>
    /// Why a build leaves a script out, to follow its name; empty for script_use::COMPILED.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view script_use_reason(script_use use) noexcept;

    /// <summary>
    /// Why the file at 'relativePath', relative to the assets folder with forward slashes, can't be a script of the
    /// project, in a sentence that names it and says what to do; empty when it can. The names of the file and of every
    /// folder on the way must be ones every system can store, without '#', which begins a sub-asset's name in an asset
    /// path, and the asset database must not leave the file out (assets::is_left_out_of_scan()). Decides by the path
    /// alone. 'assetsFolder' is script_assets_folder(), for the sentence.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string script_path_problem(
      std::string_view relativePath,
      std::string_view assetsFolder
    );

    /// <summary>
    /// Whether a build would compile only scripts that can be assets. Ask before the build starts: the one before stays
    /// in place then. INVALID_STATE (core) with the sentences to show for what is on disk now: a script with a
    /// script_path_problem(), a linked folder that leads to scripts, and a link to a file outside the assets folder.
    /// The asset database lists nothing in a linked folder. A folder that cannot be listed is passed over.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<void> check_script_places(
      const std::filesystem::path &assetsDirectory,
      std::string_view assetsFolder
    );

    /// <summary>
    /// The C# files a person may take for scripts of the game although they lie outside its assets: those directly in
    /// the project's folder and those in old_scripts_folder(). A file that a link leads to inside the assets is none.
    /// Sorted; a folder that cannot be listed is left out.
    /// </summary>
    [[nodiscard]] CONJURE_API std::vector<std::filesystem::path> find_stray_scripts(
      const std::filesystem::path &projectRoot,
      const std::filesystem::path &assetsDirectory
    );

    /// <summary>
    /// What find_scripts() does about a folder it may not list.
    /// </summary>
    enum class unreadable_folders : u8 {
        REFUSE,     // fails: the list would be missing scripts without saying so
        SKIP,       // leaves the folder out
    };

    /// <summary>
    /// The C# files on disk that a build of the assets folder 'folder' takes, sorted and spelled below 'folder' as it
    /// was given. For the scripts of a project, ask find_project_scripts(). Leaves out every folder named bin or obj,
    /// and outside Windows an ending that is not in lower case. A link to a folder is not followed. Empty when there is
    /// no such folder. IO_FAILURE (core) naming 'folder' and the folder below it that cannot be listed.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<std::vector<std::filesystem::path>> find_scripts(
      const std::filesystem::path &folder,
      unreadable_folders unreadable = unreadable_folders::REFUSE
    );

    /// <summary>
    /// The names of 'files' for a sentence: "Swing.cs, Door.cs and 3 more".
    /// </summary>
    [[nodiscard]] CONJURE_API std::string name_files(std::span<const std::filesystem::path> files);

    /// <summary>
    /// The sentence for C# files of find_stray_scripts(): "Swing.cs is outside assets, so it isn't compiled."
    /// </summary>
    [[nodiscard]] CONJURE_API std::string stray_scripts_message(
      std::span<const std::filesystem::path> strays,
      std::string_view assetsFolder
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

    /// <summary>
    /// How the files a build compiled differ from the project's scripts.
    /// </summary>
    struct script_build_difference {
        std::vector<std::string> unknown = {};      // asset paths that were compiled and are not in the list
        // Those of the list that were not compiled. The project file removes one whose use is COMPILED.
        std::vector<project_script> leftOut = {};
    };

    /// <summary>
    /// Compares the files a finished build compiled with 'scripts', the list of find_project_scripts() from before it.
    /// INVALID_STATE (core) naming each compiled file that lies outside 'assetsDirectory' behind a link: no asset
    /// stands for it. 'assetsFolder' is script_assets_folder(), for that message.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<script_build_difference> compare_compiled_scripts(
      std::span<const std::filesystem::path> compiled,
      std::span<const project_script> scripts,
      const std::filesystem::path &assetsDirectory,
      std::string_view assetsFolder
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
    /// The file of 'input' as it is now, with its new hash and state, when it is not in the state it was hashed in:
    /// somebody saved it since, or the build wrote it. Nothing when it is, or when it cannot be read.
    /// </summary>
    [[nodiscard]] CONJURE_API std::optional<script_build_input> rewritten_script_build_input(
      const script_build_input &input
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
