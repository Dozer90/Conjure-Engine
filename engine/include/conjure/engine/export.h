#pragma once

#include "conjure/engine/engine_context.h"

#include "conjure/core/api.h"
#include "conjure/core/file_lock.h"
#include "conjure/core/log.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <array>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

// The export pipeline (docs/design/06_engine_loop.md 3.6, ARCHITECTURE.md 8, R21): the one owner of
// `conjure_editor --export <dir>` and the editor's project.export command. export_pipeline::run() is synchronous;
// begin() and export_run::advance() let a host spread the same work over its frames: a step starts cmake or a dotnet
// command, and the host looks at it between two frames instead of waiting for it (code sweep F490). The pipeline
// runs on the main thread, at a point where no job reads the asset database. Only the optional player check runs
// on its own thread with no access to the engine context. Steps, each logged; the first that fails
// ends the export with EXPORT_FAILED.
//
// <dir>, the folder the user chose, stays as it was until everything else is done. The steps write into
// <dir>/.conjure_export/new, on the same drive, and the end of step 6 moves that into <dir> by renaming. An export
// that fails or is cancelled leaves <dir> as it found it, and so does a move that fails, which is undone. When the
// process dies during the move, <dir> holds parts of two exports: project::load refuses it, and
// repair_interrupted_export() below, which every export into <dir> begins with, puts the earlier files back.
//
//   1  build the game's C++ add-ons in Distribution with cmake: the project's own modules that ship with a binary, the
//      one in <project> and those in its module folders, never a plugin of the engine. One cmake --build --preset when
//      project.json names a preset ("extensions": {"build": ...}), else one for each <module>/build that CMake has
//      configured. An add-on with a CMakeLists.txt and neither refuses the export before step 1 (EXPORT_FAILED naming
//      this step), so nothing is written. One without sources came as a finished binary and ships as it is, with a line
//      in the log. A build of one configuration (Ninja, Makefiles) ignores the one it is told and succeeds, and an old
//      binary must not ship as the new one. So the step reads the CMakeCache.txt of a <module>/build first, and fails
//      when it has no Distribution or was made for another folder; the binary stays where it is. A cache that names no
//      configuration doesn't tell, and the folder of a preset is not known: there the last Distribution binary lies
//      outside bin/<platform>-<arch>-distribution/ meanwhile, an add-on with sources that gets no new one fails the
//      step, and one without gets its own back. When the step fails, the old ones are back too. A game with C++ add-ons
//      holds lock_addon_builds() until step 4 has copied them, also when nothing is built
//   2  assets::asset_cooker::cook -> cooked/content.cpak + manifest.json, and CONTENT_NOTICES.txt when a cooked
//      asset's licence asks for a notice. The pack also holds the content folder of each module step 4 ships, as
//      modules://<name>/ assets, whether something refers to them or not (code sweep F034)
//   3  dotnet publish Conjure.Bootstrap + dotnet build the game scripts -> managed/ (scripting enabled), both
//      compiling in export_settings::artifactsDirectory, by default a folder the step removes when it ends. An
//      installed editor has no Conjure.Bootstrap project: it names the prebuilt SDK of its install layout instead
//      (export_settings::prebuiltManagedDirectory, owner decision OWN-INSTALL), which the step copies, building only
//      the game scripts against it, so a project without game scripts needs no .NET SDK at all. A scripts project
//      that references Conjure.Managed.dll but not Conjure.Ui.dll (one written before Conjure.Ui existed) gains that
//      reference in place first (add_ui_reference_to_game_project() below, with a note in the report); one that
//      cannot be updated is built as it is, with a warning. C# files in the project's old scripts folder refuse the
//      export before step 1, and so does a script the build takes from outside the assets folder. Either way the step
//      leaves the XML documentation files of the assemblies (<stem>.xml beside <stem>.dll) out of managed/,
//      since only IDEs read them (code sweep B3-DL1-EXPORT-XML). Before the first
//      dotnet command the step asks dotnet for its SDK (find_dotnet_sdk() below) and fails
//      naming the version global.json asks for and Microsoft's download page when there is no usable one. With
//      scripting disabled in the configuration (--no-scripting) an export that asks for managed code of a project
//      that enables scripting is refused before step 1 (EXPORT_FAILED naming this step), so nothing is written
//   4  modules::module_manager::export_layout(DISTRIBUTION): the modules that are loaded, each with a module.json
//      that lists no content folder, since step 2 packed it. Before step 1, with
//      nothing written yet, the project's modules are compared with them. EXPORT_FAILED names this step and each
//      module that failed to load, whose manifest was rejected as the engine started, that did not come back from a
//      reload, that is faulted, that came into a module folder of the project since, or that is not loaded and
//      required (modules.required, the game module); so does a shipped one that requires an editor-only module. One
//      that was unloaded and is not required is left out with a warning. A module for other platforms, an
//      editor-only one and one that was only found outside the project are left out without a word
//   5  copy the Distribution conjure_runtime, conjure_shared and shaders/, with THIRD_PARTY_NOTICES.txt
//      (the licence notices the build wrote next to the runtime) and what an MSVC build placed there: nethost.dll
//      and the Visual C++ runtime DLLs (every vcruntime140*.dll and msvcp140*.dll but those of the debug runtime);
//      then the library of each runtime component the cook needs (conjure_freetype for a DYNAMIC font,
//      docs/design/19_ui_system.md 12.1.15), whose notices THIRD_PARTY_NOTICES.txt gains: the base file's bytes,
//      then for each component in id order a blank line and the bytes of THIRD_PARTY_NOTICES.<id>.txt. An export
//      that asks for the shaders from a distribution directory without shaders/index.json is refused before step 1
//      (EXPORT_FAILED naming this step), so nothing is written: its game could not draw
//   6  write project.json with "cooked": true, cooked_root "cooked" and rendering.gpu_validation "off" (a
//      Distribution build never enables GPU validation, code sweep F458; --gpu-validation still sets it for a run);
//      when step 3 published managed code, scripting.assembly names the game assembly in managed/: the file
//      name the project's scripting.assembly ends in (a report warning says when that file is not there), or, when
//      it names none, <stem>.dll of scriptsProject once step 3 published that file (otherwise none, and a warning);
//      modules.search_paths is ["modules"], where step 4 put them all, and modules.required loses the editor-only
//      modules, with a warning for each;
//      runtime_components lists what the game may load, the copied components with their file identity included;
//      every other key of the project's "rendering" section, rendering.defaults included, ships as the project has
//      it, and defaults the runtime would refuse (renderer::render_settings_from_json) refuse the export before
//      step 1 (EXPORT_FAILED naming this step), so nothing is written. Then the finished export moves into <dir>
//
// What the move replaces (code sweep F461). A <dir> whose project.json says "cooked": true holds an earlier export,
// which is replaced only with export_settings::replaceEarlierExport (ALREADY_EXISTS (core) otherwise, before any work,
// and again when step 2 begins and before the move, for a game that appeared since). A project.json that is any other
// JSON object is a project's, which no export replaces, and one that is no JSON object may be: BAD_ARGUMENTS for both,
// at the same three times.
// What an export writes goes then: cooked/, managed/, modules/, shaders/, CONTENT_NOTICES.txt, project.json and the
// files step 5 copies. A link is removed as a link and what it points at stays; a link named like one of those folders
// is refused before any work where the export writes that folder (EXPORT_FAILED). Any other file stays. A <dir> without
// such a project.json, and one that is or holds a folder the export reads from (the distribution directory, the
// prebuilt SDK, the project, the running program's folder), loses only the files the new export has as well: the report
// warns when it holds any of those names, which then ship with the export, and names the files replaced in a <dir> that
// was no earlier export. The report also warns when the earlier export's runtime went and step 5 copied none.
//
// A file that is in use, as those of a running game are on Windows, cannot be replaced. That refuses the export before
// step 1 (EXPORT_FAILED naming the file). When the game was started since, the move waits for it, for as long as the
// host polls (see export_run::waiting_for()) and for about two seconds under export_wait::BLOCK.
// An export is refused as well when its drive has less room than the files it copies need; the pack's size is known
// only after the cook, and then the rest is asked about again.
//
// The exported folder runs standalone: conjure_runtime --project <dir>. On Windows that holds without the
// Microsoft Visual C++ Redistributable when the distribution directory held the Visual C++ runtime DLLs, as the
// bin folder of an MSVC Distribution build does when its configure found the toolchain's redistributable folder
// (runtime/CMakeLists.txt warns when it did not; a build against the static runtime needs none and copies none).
// A folder without them is exported all the same, and a pipeline built against Microsoft's standard library and
// its DLL runtime (/MD) adds a warning to the report. The pipeline knows its own build only: a distribution
// directory produced by another build is judged by the build that exports it. The debug runtime (a 'd' after
// "140" or at the end of the name: vcruntime140d.dll, msvcp140_1d.dll) must not be redistributed; step 5 leaves
// it in the distribution directory and names it in a warning. The Universal CRT, part of Windows 10 and later,
// is not copied. A game module that imports another redistributable library (concrt140.dll, an OpenMP runtime)
// ships it itself.
//
// Licence notices (06 D15): the exported binaries are Conjure (Apache-2.0) and the third-party software linked
// into it, and their licences ask that the notices travel with the binaries. THIRD_PARTY_NOTICES.txt holds them
// for the build that produced the distribution directory; step 5 copies it whenever it copies the runtime. A
// distribution directory without the file is exported all the same, with a warning in the report. The file
// covers the engine only: what a game adds (native modules, NuGet packages, assets) is the game's to list, except
// the fonts it cooks, whose licences CONTENT_NOTICES.txt lists (19 12.1.10). A runtime component the game needs
// ships with its notices or not at all: a component library or notices fragment missing from the distribution
// directory fails the export.
//
// export_report::notes says why an optional piece ships (the default font family, an engine font, a runtime
// component), naming the first thing found that uses it; each note is also logged once at INFO with the "export: "
// prefix, so the editor's Console and a headless log show it.

namespace conjure::engine {

    // The .NET SDK the engine's managed code needs (owner decision OWN-INSTALL): the version global.json at the root
    // of the engine's source names, baked in when the engine is configured so that an installed editor, which has no
    // source tree, still knows it; Microsoft's download page for it; and the probe that export step 3 and the editor's
    // script.compile run when they find no usable SDK. The SDK is an optional download: only an export of a project
    // with game scripts, an export from an engine source tree and script.compile build managed code. Nothing here
    // downloads anything.

    /// <summary>
    /// The SDK version global.json at the root of the engine's source names ("10.0.100"), as it read when the engine
    /// was configured.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view required_dotnet_sdk_version() noexcept;

    /// <summary>
    /// Microsoft's official download page of the release that holds required_dotnet_sdk_version(), named by its
    /// major and minor version ("https://dotnet.microsoft.com/download/dotnet/10.0").
    /// </summary>
    [[nodiscard]] CONJURE_API std::string dotnet_sdk_download_page();

    /// <summary>
    /// True when 'version', the text `dotnet --version` prints ("10.0.103", "11.0.100-preview.1"), names
    /// required_dotnet_sdk_version() or a later SDK. Major, minor and patch compare as numbers, and a prerelease of
    /// the required version itself is older than it. Whitespace around the text is ignored; text that does not start
    /// with three dot-separated numbers, or that continues after them with anything but a '-' or '+' suffix, is false.
    /// </summary>
    [[nodiscard]] CONJURE_API bool is_usable_dotnet_sdk_version(std::string_view version) noexcept;

    /// <summary>
    /// The message for a build that found no usable SDK: 'detail' (what was found instead), the version required as
    /// global.json names it and the download page. It never asks for anything to be fetched automatically.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string missing_dotnet_sdk_message(std::string_view detail);

    /// <summary>
    /// Runs `<dotnet> --version` in 'workingDirectory' (dotnet reads the global.json in it or above it from there)
    /// and returns the version of the SDK it selects. DEPENDENCY_FAILURE (core) carrying missing_dotnet_sdk_message()
    /// when dotnet could not be started, did not answer within 'timeoutSeconds' (0 waits without a limit), exited
    /// with a code other than 0 (no SDK installed, or none that such a global.json accepts) or printed a version that
    /// is_usable_dotnet_sdk_version() refuses; UNSUPPORTED (core) carrying deep_build_folder_message() when Windows
    /// starts no program in 'workingDirectory', which must exist; empty runs in the current directory.
    /// Blocks the calling thread while dotnet runs, or until a stop is requested through 'stop'.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<std::string> find_dotnet_sdk(
      std::string_view dotnet,
      const std::filesystem::path &workingDirectory,
      f64 timeoutSeconds,
      const std::stop_token &stop = {}
    );

    /// <summary>
    /// The message for a folder no build tool can run in because it is longer than Windows allows
    /// (core::can_start_process_in()): how long it is, the limit and what to do. Empty when they can. 'folder' is the
    /// one the tool runs in and 'name' what the message calls it. module.build, script.compile and an export ask this
    /// before they start any work, so that a person is not told to install a tool they have.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string deep_build_folder_message(
      const std::filesystem::path &folder,
      std::string_view name = "project's folder"
    );

    /// <summary>
    /// True for a non-empty text of letters, digits, '_', '-', and '.' that does not start with '-', so that no tool
    /// can read it as an option.
    /// </summary>
    [[nodiscard]] CONJURE_API bool is_safe_tool_argument(std::string_view text) noexcept;

    /// <summary>
    /// What cmake is told, in the project's folder, to build the C++ add-on 'name' in 'folder': the preset that
    /// "extensions": {"build": ...} of the project names, else the build folder CMake has configured in 'folder'/build.
    /// INVALID_STATE (core), saying what the person has to set up, when there is neither or the preset's name is not
    /// safe. Step 1 of an export and module.build share it.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<std::vector<std::string>> addon_build_arguments(
      const project &loaded,
      std::string_view name,
      const std::filesystem::path &folder,
      std::string_view configuration
    );

    /// <summary>
    /// Advice when a failed add-on build needs a Visual Studio build environment. Empty when the
    /// tool output and the inherited environment do not identify that problem.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view addon_toolchain_advice(std::string_view output);

    /// <summary>
    /// Takes .conjure/addon_build.lock in the project's folder. Two cmakes at once spoil each other's files, and one
    /// must not write a binary that is being copied. module.build holds it until the cmake of addon_build_arguments()
    /// has ended. An export of a game with C++ add-ons holds it from begin() until step 4 has copied them, also when it
    /// builds none. INVALID_STATE (core), with a text for the person, while another one has it, in this editor or in a
    /// second one. Not held on a volume without locks.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<core::file_lock> lock_addon_builds(const project &loaded);

    // A game's scripts project written before Conjure.Ui existed references Conjure.Managed.dll alone. Conjure.Managed
    // names types that now live in Conjure.Ui (Color, the base class of the engine's exceptions): its type forwarders
    // let a Game.dll built earlier bind, but a compile of a script that names one of them needs the Conjure.Ui
    // reference too (CS1070, CS0012). script.compile and export step 3 add it to such a project before they build,
    // and ui.generate before the code it writes needs it.

    /// <summary>
    /// The text of a game's scripts project (Game.csproj) with a reference to Conjure.Ui.dll in ConjureManagedDir, the
    /// way the game template managed/Conjure.Templates/Game/Game.csproj holds it: right after the element of the
    /// text's Conjure.Managed reference (its &lt;/Reference&gt;, or its "/&gt;" when it closes itself) with that
    /// reference's indentation, so it shares that reference's ItemGroup and any condition on it; in an ItemGroup of
    /// its own before the last &lt;/Project&gt; when there is no such reference, or when that reference does not end
    /// before the next Reference or the end of its ItemGroup. Text inside XML comments is ignored throughout. The
    /// added lines end as the text's do (CRLF when it holds one, LF otherwise) and nothing else changes. Nothing
    /// (nullopt) when the text already names Include="Conjure.Ui". INVALID_ARGUMENT (core) when there is neither a
    /// place after a Conjure.Managed reference nor a &lt;/Project&gt;.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<std::optional<std::string>> game_project_with_ui_reference(
      std::string_view text
    );

    /// <summary>
    /// Adds the Conjure.Ui reference to the scripts project at 'project' in place when the project references
    /// Conjure.Managed.dll and not Conjure.Ui, as every Game.csproj the editor wrote before Conjure.Ui existed does;
    /// true when it replaced the file. Anything else is left as it is and gives false: a path with no regular file,
    /// a symbolic link (replacing it would not change its target), a project that names Conjure.Ui already (it is
    /// not written, so the file is unchanged) or does not reference Conjure.Managed.dll, and text with nowhere to put
    /// the reference (game_project_with_ui_reference() refuses it); the build then reports what is wrong with the
    /// file. The new text is game_project_with_ui_reference()'s, written through core::vfs::write_native_file_atomic,
    /// so the file holds the old bytes or the new ones; a read-only file is not replaced. IO_FAILURE (core) naming the
    /// file when it cannot be read or replaced.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<bool> add_ui_reference_to_game_project(
      const std::filesystem::path &project
    );

    /// <summary>
    /// Called before each step with its name and the fraction of steps completed so far, and with "done" after the
    /// last. With export_settings::checkStartup, step 6 is told as "write_project", as "check_startup" while the game
    /// is checked, and as "write_project" again when its files go to their place; "check_startup" once more says that
    /// they had changed since the check, which ends the run. The call comes from inside export_pipeline::run(),
    /// begin() or export_run::advance(): the callback must not call into the run it reports on, nor destroy it.
    /// </summary>
    using progress_fn = std::function<void(std::string_view step, f32 fraction)>;

    /// <summary>
    /// Gets a line of an export that the log level keeps out of the log.
    /// </summary>
    using hidden_line_fn = std::function<void(core::log_level level, std::string_view line)>;

    struct export_review;

    struct export_settings {
        // Created when missing; a failed or cancelled export removes it again then.
        std::filesystem::path outputDirectory = {};
        // Whether an exported game in outputDirectory may be replaced. Ask the person first: without it such a folder
        // is refused.
        bool replaceEarlierExport = false;
        // Holds conjure_runtime, conjure_shared, THIRD_PARTY_NOTICES.txt and shaders/ (and, from an MSVC build,
        // nethost.dll and the release Visual C++ runtime DLLs), and each runtime component's library with its
        // THIRD_PARTY_NOTICES.<id>.txt.
        std::filesystem::path distributionDirectory = {};
        // Asset paths ("assets://...") cooked with the closure, added to the project's own list (project.json
        // assets.always_include, project_description::alwaysInclude).
        std::vector<std::string> alwaysInclude = {};
        // Step 1 (skipped without a C++ add-on to build). False: the last Distribution build is copied, with a warning.
        bool buildNativeModule = true;
        std::string cmakeExecutable = "cmake";
        // Step 3. With scripting disabled in the engine's configuration it publishes nothing, and run() refuses the
        // export unless the project disables scripting as well.
        bool publishManaged = true;
        std::string dotnetExecutable = "dotnet";
        std::filesystem::path bootstrapProject = {};            // managed/Conjure.Bootstrap/Conjure.Bootstrap.csproj
        // Owner decision OWN-INSTALL: a folder holding the prebuilt, export-flavoured SDK (Conjure.Bootstrap and
        // Conjure.Managed as the build target conjure_managed_sdk_export publishes them into
        // <build>/bin/managed_export, with export_pipeline::MANAGED_SDK_MANIFEST_NAME), which an installed editor finds
        // in the managed/ folder beside it. Set instead of bootstrapProject (both set is BAD_ARGUMENTS): step 3 copies
        // every regular file directly in it into managed/ but the manifest and the XML documentation files of
        // its assemblies (Conjure.Managed.xml, which only IDEs read), the .pdb files only with
        // scripting.exportDebugSymbols, then builds scriptsProject against it (without game scripts it runs no
        // dotnet). Whichever way step 3 fills managed/, it then removes every documentation file there (an xml beside a
        // dll of its stem). The SDK is
        // framework-dependent and portable, so runtimeIdentifier does not apply to it and a self-contained export
        // (scripting.exportMode) is refused. A relative path is resolved against the working directory.
        std::filesystem::path prebuiltManagedDirectory = {};
        // The project file of the game's scripts. Empty = the export finds the scripts in the project's assets and
        // builds them with game_project_file(), which it writes when it is missing (project_scripts.h).
        std::filesystem::path scriptsProject = {};
        // Where both dotnet commands of step 3 compile (--artifacts-path: their obj/ and bin/ trees, never the
        // assemblies that ship). Empty = a folder of the step's own staging directory below the system's temporary
        // directory, removed with it when the step ends (a removal that fails leaves it there, with a warning in the
        // log), so an export leaves no intermediates in the engine's or the game's folders. A folder named here is
        // kept, and the export compiles into a pivot of its own in it (release_export_*), so no build without the
        // export's CI flag shares its intermediates. A relative path is resolved against the working directory; one
        // inside the output directory or the assets root is BAD_ARGUMENTS.
        std::filesystem::path artifactsDirectory = {};
        std::string runtimeIdentifier = {};                     // dotnet -r; empty = the host's
        bool copyRuntime = true;                                // step 5
        bool copyShaders = true;
        f64 processTimeoutSeconds = 1800.0;                     // per spawned tool
        // Boot the copied game before replacing any files. project.export requests this by default.
        bool checkStartup = false;
        // A time-stamped export needs a fresh leaf, even if another writer gets there first.
        bool requireNewDirectory = false;
        // Present only when a person owns the export. Reuse for the retry after a Replace question.
        std::weak_ptr<export_review> review = {};
        // For a host that keeps a log of its own: the tools' output and the warnings, each line here or in the log.
        hidden_line_fn hiddenLine = {};
        // The editor keeps these across requests, even when a client has no interactive review.
        // Clear only after delivering the report. A stand-alone window can use review instead.
        std::shared_ptr<std::vector<std::filesystem::path>> restoredFolders = {};
    };

    /// <summary>
    /// Evidence from a staged player. A passed check means 60 completed headless updates and a clean exit.
    /// </summary>
    struct export_startup_check {
        std::string status = "disabled";
        f64 durationMs = 0.0;
        u32 frames = 0;
        std::string scene = "pending";
        std::string scripts = "pending";
        std::optional<i32> exitCode = {};
        std::string cause = {};
    };

    /// <summary>
    /// One interactive export. After a failed player check a polling host can keep the staged export
    /// (still subject to verification), discard it, or leave keep empty until the person decides.
    /// Releasing the review while waiting discards the stage. Blocking exports never ask.
    /// </summary>
    struct export_review {
        struct destination;
        std::optional<export_startup_check> failure = {};
        std::optional<bool> keep = {};
        // A Replace question starts a second request for this same export. Keep the folders repaired
        // by the host's export note or the first request until the report can name them.
        std::vector<std::filesystem::path> restoredFolders = {};

        private:
            friend class export_pipeline;
            std::shared_ptr<const destination> mDestination = {};
    };

    /// <summary>
    /// A script warning that a project can address by listing files. Empty type means any packable file.
    /// A computed path has a call site and may have a known prefix. The log text stays independent of the picker.
    /// </summary>
    struct export_file_hint {
        std::string type = {};
        std::string prefix = {};
        std::string script = {};
        usize line = 0;
    };

    struct export_report {
        u32 assetCount = 0;
        u64 packBytes = 0;
        u64 contentHash = 0;
        u32 modulesExported = 0;
        bool nativeModuleBuilt = false;
        bool managedPublished = false;
        // The names of the steps that did work, in order (export_pipeline::STEP_NAMES), and of those that had none to
        // do: build_game_module when it built nothing (no C++ add-on to build, or buildNativeModule false),
        // publish_managed when it published nothing, export_modules without a module manager and copy_runtime when
        // copyRuntime is false or no distribution directory was given. Every step is in one of the two lists.
        // export_modules runs even when the project ships no module, and cook_assets and write_project always run.
        std::vector<std::string> steps = {};
        std::vector<std::string> skippedSteps = {};
        std::vector<std::string> copiedFiles = {};              // paths relative to the output directory
        std::string runtimeFile = {};                           // UTF-8 leaf, empty if no runtime was copied
        export_startup_check startupCheck = {};
        // Each is logged once its step ends, also when that step fails.
        std::vector<std::string> warnings = {};
        // The step each warning came up in (export_pipeline::STEP_NAMES or "check_startup"), empty for one about the
        // whole export. As long as 'warnings' once the export has finished.
        std::vector<std::string> warningSteps = {};
        std::map<usize, export_file_hint> fileHints = {};     // by index in warnings, for an interactive host
        // Why an optional piece ships: a default font family a text node uses, an engine font, a runtime component a
        // cooked asset needs. Each is logged at INFO as it is added.
        std::vector<std::string> notes = {};
        f64 elapsedSeconds = 0.0;
    };

    /// <summary>
    /// What export_run::advance() does about a tool a step runs (cmake in step 1, each dotnet command of step 3).
    /// POLL returns at once while the tool runs, for a host that draws between two calls. BLOCK waits for the tool
    /// to exit, as export_pipeline::run() does.
    /// </summary>
    enum class export_wait : u8 {
        POLL,
        BLOCK
    };

    /// <summary>
    /// Detail within the current step for a window. Zero total means the amount of work is not known yet.
    /// </summary>
    struct export_piece {
        std::string_view action = {};   // a literal, independent of the run's lifetime
        u64 done = 0;
        u64 total = 0;
        bool bytes = false;
    };

    /// <summary>
    /// One export in progress (export_pipeline::begin), for a host that spreads the six steps over its frames.
    /// Main thread only, and only where export_pipeline::run() may be called. It holds copies of the project and
    /// the engine configuration taken at begin(), so a change to either after that does not reach the export, and
    /// pointers to the engine's asset database, job system and module manager: destroy it before the engine shuts
    /// those down. Destroying an unfinished run is cancel().
    /// </summary>
    class CONJURE_API export_run {
        private:
            friend class export_pipeline;       // begin() builds the state

            struct state;
            std::unique_ptr<state> mState{};

        public:
            /// <summary>
            /// For export_pipeline::begin() only: nothing else can build a state. 'initial' is not null.
            /// </summary>
            explicit export_run(std::unique_ptr<state> initial);
            ~export_run();

            export_run(const export_run &) = delete;
            export_run &operator=(const export_run &) = delete;

        public:
            /// <summary>
            /// True once the last step ended, a step failed or the run was cancelled: take_result() says which.
            /// </summary>
            [[nodiscard]] bool finished() const noexcept;

            /// <summary>
            /// The next step, "check_startup" during the optional check in step 6, or "done" once finished.
            /// </summary>
            [[nodiscard]] std::string_view current_step() const noexcept;

            /// <summary>
            /// Goes on with current_step() and returns. A step without a tool is done in one call, which blocks
            /// for as long as the work takes (the cook is the long one). A step that runs cmake or a dotnet command
            /// starts it and returns: the calls after that return at once while it runs (POLL) or wait for it to
            /// exit (BLOCK), and the call that sees it end goes on with the step. A call that ends a step tells the
            /// progress callback the next step's name, or "done", before it returns, so a host that draws between
            /// two calls shows a step before the call that works on it. A step or a tool that fails ends the run,
            /// and so does a tool that outlives export_settings::processTimeoutSeconds: it is killed, with POLL as
            /// with BLOCK. Nothing when finished.
            ///
            /// Two waits for a tool remain inside a call, with POLL too: step 3 asks `dotnet --version` before its
            /// first command and waits for the answer, and a tool that has exited while a process it started still
            /// holds its output open is waited for until the output closes or the timeout passes.
            ///
            /// Step 6 ends by moving the export into its folder. While a program uses a file it would replace, a call
            /// with POLL moves nothing and returns, waiting_for() says why, and a later call goes on once the file is
            /// free; the finished export is kept meanwhile. With BLOCK a file that is still in use after about two
            /// seconds is EXPORT_FAILED naming write_project.
            /// </summary>
            void advance(export_wait wait);

            /// <summary>
            /// Like advance, but captures assets for a windowed cook, polls its worker, and returns between
            /// main-thread operations when more() says this frame's budget is spent. Use throughout a run.
            /// </summary>
            void advance_frame(export_wait wait, const std::function<bool()> &more);
            [[nodiscard]] export_piece piece() const;

            /// <summary>
            /// Signals a worker to stop. Call once per frame until finished() so even an indivisible
            /// import or a slow write does not stall the window. Destruction still drains synchronously.
            /// </summary>
            void cancel_frame();

            /// <summary>
            /// What the export waits for the person to do, as a sentence that names the file and the folder; empty
            /// while it waits for nothing. Valid until the next call of advance() or cancel().
            /// </summary>
            [[nodiscard]] std::string_view waiting_for() const noexcept;

            /// <summary>
            /// The result of the startup check, available even after take_result() reports an error.
            /// </summary>
            [[nodiscard]] const export_startup_check &startup_check() const noexcept;

            /// <summary>
            /// Ends the export now: the result is CANCELLED (core) naming the step that was next or under way. A
            /// tool that is running is killed, and the call returns once the tool and whatever holds its output
            /// are gone. The other processes it started are told to end and are not waited for, so step 3's
            /// staging directory can still be in use when the call removes it: it then stays, with a warning.
            ///
            /// What the finished steps wrote is removed, and the output directory is as it was before the export, an
            /// earlier export in it included. Nothing when finished.
            /// </summary>
            void cancel();

            /// <summary>
            /// The report, or the error that ended the export. INVALID_STATE (core) before finished(), and for
            /// every call after the first that gave the result.
            /// </summary>
            [[nodiscard]] core::result<export_report> take_result();
    };

    /// <summary>
    /// Makes 'folder' whole again when an export into it was killed. True when that export was being moved into place
    /// and the files it had put aside, the earlier export's, are back; false when it had nothing to put back. Either
    /// way what the killed export left in .conjure_export there is gone. Every export does this for its own output
    /// directory, so only a host that knows of an earlier one calls it. ALREADY_EXISTS (core) when .conjure_export was
    /// not made by an export, INVALID_STATE (core) while another export writes into the folder, UNSUPPORTED (core) when
    /// another version of Conjure left it, NOT_FOUND (core) when it lost its state.json but holds files that were put
    /// aside, PERMISSION_DENIED (core) when that file names a path outside 'folder'. A state.json that cannot be used
    /// stops every later call too, and the error says what a person has to do. Any other error names every file that is
    /// in the way (one is removed from 'folder' only when it is the one the killed export wrote, or a copy of the one
    /// it put aside), and then nothing has changed, or the one that could not be moved or removed. A later call goes
    /// on from there.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<bool> repair_interrupted_export(const std::filesystem::path &folder);

    class CONJURE_API export_pipeline {
        public:
            /// <summary>
            /// The step names reported through progress_fn and export_report::steps or skippedSteps, in order.
            /// </summary>
            static constexpr std::array<std::string_view, 6> STEP_NAMES = {
                "build_game_module",
                "cook_assets",
                "publish_managed",
                "export_modules",
                "copy_runtime",
                "write_project",
            };

            /// <summary>
            /// The file of licence notices a build writes next to conjure_runtime and step 5 copies into the
            /// output: Conjure's own notice and licence, then those of the third-party software that build
            /// links (docs/design/06_engine_loop.md D15).
            /// </summary>
            static constexpr std::string_view NOTICES_FILE_NAME = "THIRD_PARTY_NOTICES.txt";

            /// <summary>
            /// The file step 2 writes into the output when a cooked asset's licence asks for a notice: one entry per
            /// text of the notices the cook's export inspectors gave (a font's licence, copyright and licence text),
            /// under the names of the assets that share it (a font's family and document), in the cook's sorted order
            /// (docs/design/19_ui_system.md 12.1.10).
            /// </summary>
            static constexpr std::string_view CONTENT_NOTICES_FILE_NAME = "CONTENT_NOTICES.txt";

            /// <summary>
            /// The file that marks a folder as the prebuilt SDK of export_settings::prebuiltManagedDirectory. The build
            /// target conjure_managed_sdk_export writes it after its publish succeeded: a JSON object with
            /// "schema_version" 1, "kind" "conjure_managed_sdk_export", "host_mode" "framework_dependent" and
            /// "native_api_hash", the CONJURE_NATIVE_API_HASH (conjure/scripting/native_api_hash.h) of the build, as
            /// hexadecimal text ("0x...").
            /// </summary>
            static constexpr std::string_view MANAGED_SDK_MANIFEST_NAME = "conjure_managed_sdk.json";

            /// <summary>
            /// The file name of the runtime executable step 5 copies from export_settings::distributionDirectory:
            /// conjure_runtime.exe on Windows, conjure_runtime elsewhere.
            /// </summary>
            [[nodiscard]] static std::string runtime_executable_name();

            /// <summary>
            /// The files step 5 takes from export_settings::distributionDirectory for each runtime component the
            /// engine ships (docs/design/19_ui_system.md 12.1.15), component by component: its library
            /// (conjure_freetype.dll on Windows, libconjure_freetype.so on Linux), then its licence notices
            /// THIRD_PARTY_NOTICES.&lt;id&gt;.txt. Step 5 copies a component only into a game whose cook needs it, so a
            /// distribution directory that should serve every game, such as an installed editor's player folder,
            /// holds them all.
            /// </summary>
            [[nodiscard]] static std::vector<std::string> runtime_component_files();

            /// <summary>
            /// The steps, in order, that have something to do for this project: no step 1 without a C++ add-on to build
            /// or without 'buildsModule' (export_settings::buildNativeModule), no step 3 without scripts, no step 4
            /// without a module that ships. Step 1 is there for an add-on whose build is not set up, which begin()
            /// refuses. 'manager' may be null.
            /// </summary>
            [[nodiscard]] static std::vector<std::string_view> steps_with_work(
              const project &loaded,
              const modules::module_manager *manager,
              bool buildsModule
            );

        private:
            engine_context *mContext = nullptr;

        public:
            /// <summary>
            /// Binds the pipeline to a running application's context: it needs the project, the asset
            /// database and manager, the module manager and the job system.
            /// </summary>
            explicit export_pipeline(engine_context &context);
            ~export_pipeline();

            export_pipeline(const export_pipeline &) = delete;
            export_pipeline &operator=(const export_pipeline &) = delete;

        public:
            /// <summary>
            /// Runs the six steps. EXPORT_FAILED names the step and the cause, and the output directory is as it was
            /// before the call. ALREADY_EXISTS (core), before step 1, when it holds an exported game and
            /// export_settings::replaceEarlierExport is not set, and EXPORT_FAILED when a program uses a file of that
            /// game or the drive has too little room. INVALID_STATE (core) when the context has no project or no
            /// asset database (a cooked project cannot be exported again). BAD_ARGUMENTS for an empty output
            /// directory, the project directory itself or another project's, or a folder inside the assets root or
            /// the content folder of a loaded module, and for an artifacts directory inside the output directory or
            /// one of those (checked once the output directory exists, before step 1; the refusal removes the folders
            /// the export created for the output again, so it writes nothing).
            /// EXPORT_FAILED naming build_game_module, before the output directory is created, when buildNativeModule
            /// is set and the build of a C++ add-on is not set up (addon_build_arguments()), and when the game has C++
            /// add-ons and another build or export of them is running (lock_addon_builds()). A new
            /// shippable C++ add-on that is absent from the open project's registry needs a reopen first.
            /// EXPORT_FAILED naming publish_managed, before the output directory is created, when publishManaged is
            /// set and the project enables scripting but the engine's configuration disables it (--no-scripting):
            /// the exported runtime would start the .NET host and find no managed code. EXPORT_FAILED naming
            /// write_project, before the output directory is created, when project.json "rendering.defaults" is
            /// not valid (renderer::render_settings_from_json; the message carries the first problem's slash path
            /// and reason; unknown keys are not problems): the exported runtime reads it strictly and would refuse
            /// to start. A build without the renderer checks nothing. BAD_ARGUMENTS, before the output directory
            /// is created, when the settings name both bootstrapProject and prebuiltManagedDirectory, and, before
            /// step 1, when step 3 would copy a prebuilt SDK that lies inside
            /// the output directory (an existing one, then, which keeps what it held). EXPORT_FAILED naming
            /// publish_managed, before the output directory is created, when step 3 would copy a prebuilt SDK whose
            /// folder lacks MANAGED_SDK_MANIFEST_NAME, holds one of another kind, schema, host mode or native API hash
            /// than this engine's, misses Conjure.Bootstrap.dll, its runtimeconfig.json or Conjure.Managed.dll, or
            /// when the export is self-contained. EXPORT_FAILED naming publish_managed and carrying
            /// missing_dotnet_sdk_message() when step 3 is about to run dotnet and
            /// find_dotnet_sdk() finds no usable SDK. A
            /// distribution directory without Visual C++ runtime DLLs is not an error: a pipeline built with MSVC
            /// against the DLL runtime reports it as a warning. Debug runtime DLLs in it are not copied and are
            /// named in a warning. Neither is a directory without NOTICES_FILE_NAME an error: the report warns
            /// that the game carries no licence notices. EXPORT_FAILED naming copy_runtime, the component and the file
            /// when the distribution directory lacks the library of a runtime component the cook needs or its
            /// THIRD_PARTY_NOTICES.<id>.txt. With copyRuntime false or no distribution
            /// directory such a component is not copied or listed, and the report warns that the game lacks it.
            /// </summary>
            [[nodiscard]] core::result<export_report> run(
              const export_settings &settings,
              const progress_fn &progress = {}
            );

            /// <summary>
            /// Starts an export that the caller advances step by step. It checks the settings exactly as run() does
            /// before step 1 (the same errors in the same order, and nothing written on a refusal), creates the
            /// output directory, tells 'progress' the first step's name and returns the run, which has done no
            /// step's work yet. 'settings' and 'progress' are copied. run() is begin() followed by
            /// export_run::advance() until the run has finished.
            ///
            /// Only one export at a time can write into an output directory, in this process or another: a second one
            /// is refused here, or by its step 2 when both had begun, also when the first one has finished by then and
            /// 'settings' does not allow to replace its game.
            ///
            /// The modules that ship are the ones loaded now. A step may therefore fail with one error run()
            /// cannot meet: EXPORT_FAILED naming cook_assets or export_modules, and the modules that came or
            /// went, when the modules that ship are no longer the same at the start of step 2 or of step 4 (a
            /// module that was unloaded and loaded again in between changes nothing).
            /// </summary>
            [[nodiscard]] core::result<std::unique_ptr<export_run>> begin(
              const export_settings &settings,
              const progress_fn &progress = {}
            );
    };
}
