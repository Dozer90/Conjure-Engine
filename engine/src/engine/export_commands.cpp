#include "engine/export_commands.h"

#include "conjure/engine/log_category.h"
#include "conjure/engine/project_scripts.h"

#include "conjure/core/assert.h"
#include "conjure/core/error.h"
#include "conjure/core/log.h"
#include "conjure/core/native_path.h"
#include "conjure/core/types.h"

#include <format>
#include <fstream>
#include <optional>
#include <string_view>
#include <system_error>
#include <utility>

using namespace conjure;
using namespace conjure::engine;

namespace {

    // Code sweep F776: only an export builds as a CI build. The SDK then turns on DeterministicSourcePaths and maps
    // every source root to /_/, /_1/, ... in the paths the compiler records (the .pdb path in the assembly, the
    // documents of the .pdb, CallerFilePath), so no folder of the exporting machine ships with the game. Local builds
    // never pass it, so they keep the real paths a debugger needs (cmake/ConjureManaged.cmake, managed_build_runner).
    constexpr const char *CONTINUOUS_INTEGRATION_BUILD = "-p:ContinuousIntegrationBuild=true";

    // #279: a CI build would also make Source Link write the URL of the repository's remote into every .pdb, and a
    // game that keeps its debug symbols would ship the address of its repository, a private one too. Source control
    // still gives the repository's root without it, so the paths stay mapped as above.
    constexpr const char *NO_SOURCE_LINK = "-p:EnableSourceLink=false";

    // Follow-up FU-PDB: source control supplies a source root only in a git repository with at least one commit, so
    // a project outside one kept every path. The export makes each project it builds import this file (MSBuild
    // imports CustomAfterMicrosoftCommonTargets at the end of the common targets, and the global property reaches
    // the projects the bootstrap references). Its target runs after source control filled SourceRoot and before
    // the roots are mapped; it adds the project's directory only when no root came from source control, so a
    // project in a repository keeps the mapping Source Link agrees with. It adds the intermediate directory always
    // (follow-up FU-ARTIFACTS): it lies below the export's artifacts directory, by default in the system's temporary
    // directory outside every repository, where no root of source control covers the generated sources and the .pdb
    // the CodeView entry names. The paths go through MSBuild's Escape so that the item Include takes them
    // literally, never as a list or a wildcard. The file is engine/src/engine/managed_build.targets
    // (managed_build_targets()); the publish of the prebuilt SDK (conjure_managed_sdk_export, managed/CMakeLists.txt,
    // owner decision OWN-INSTALL) imports the same file.
    constexpr std::string_view BUILD_TARGETS_FILE_NAME = "managed_build.targets";

    // The flag changes no input MSBuild's incremental check looks at, so a build sharing its intermediates with a
    // build without the flag reuses the assembly that one compiled: an export after a Release script.compile would
    // ship the machine's paths, and a Release script.compile after an export would hand the debugger /_/ paths
    // (code sweep F776). Both commands therefore compile below the export's artifacts directory (follow-up
    // FU-ARTIFACTS: before it the publish used managed/Directory.Build.props' default, build/managed_artifacts of
    // the engine's source tree), and inside it into a pivot no build without the flag uses, in case the caller
    // named a folder other builds use too. The targets map the intermediate directories wherever they lie.
    constexpr std::string_view EXPORT_PIVOT_PREFIX = "release_export_";

    // The folder of the staging directory the commands compile in when the settings name no artifacts directory.
    constexpr std::string_view STAGING_ARTIFACTS = "artifacts";
    constexpr std::string_view COMPILED_SCRIPTS_FILE_NAME = "compiled.txt";

    // Code sweep B3-DL1-EXPORT-XML: the extension of the XML documentation file the compiler writes beside an
    // assembly (GenerateDocumentationFile) and the extension of that assembly. Both are compared without regard to
    // ASCII case.
    constexpr std::string_view DOCUMENTATION_EXTENSION = ".xml";
    constexpr std::string_view ASSEMBLY_EXTENSION = ".dll";

    using native_char = std::filesystem::path::value_type;
    using native_view = std::basic_string_view<native_char>;

    /// <summary>
    /// A file name directly in a folder and whether it is a regular file (a link counts as what it points at).
    /// </summary>
    struct listed_file {
        std::filesystem::path name = {};
        bool regular = false;
    };

    /// <summary>
    /// The path as UTF-8, the encoding core::process takes; path::string() would give the ANSI code page on
    /// Windows.
    /// </summary>
    [[nodiscard]] std::string utf8(const std::filesystem::path &path) {
        const std::u8string text = path.u8string();
        return std::string(text.begin(), text.end());
    }

    /// <summary>
    /// The path with '/' separators as UTF-8, for messages.
    /// </summary>
    [[nodiscard]] std::string display(const std::filesystem::path &path) {
        const std::u8string text = path.generic_u8string();
        return std::string(text.begin(), text.end());
    }

    /// <summary>
    /// The path as UTF-8 with the characters MSBuild treats specially in a command-line property value escaped
    /// (%XX, which MSBuild decodes): ';' and ',' separate properties, '"' quotes, and '%' starts an escape itself.
    /// dotnet hands -o and --artifacts-path to MSBuild as properties too, so they need the same treatment.
    /// </summary>
    [[nodiscard]] std::string property_value(const std::filesystem::path &path) {
        const std::string text = utf8(path);
        std::string escaped = {};
        escaped.reserve(text.size());
        for (const char character : text) {
            switch (character) {
                case '%': {
                    escaped += "%25";
                    break;
                }
                case ';': {
                    escaped += "%3B";
                    break;
                }
                case ',': {
                    escaped += "%2C";
                    break;
                }
                case '"': {
                    escaped += "%22";
                    break;
                }
                default: {
                    escaped += character;
                    break;
                }
            }
        }
        return escaped;
    }

    /// <summary>
    /// The MSBuild properties that keep the .pdb files out of a Release output.
    /// </summary>
    void strip_debug_symbols(std::vector<std::string> &arguments) {
        arguments.emplace_back("-p:DebugType=none");
        arguments.emplace_back("-p:DebugSymbols=false");
    }

    /// <summary>
    /// The arguments that make a command map the source paths: the CI build without Source Link and the import of the
    /// source roots file.
    /// </summary>
    void map_source_roots(std::vector<std::string> &arguments, const std::filesystem::path &sourceRootsTargets) {
        arguments.emplace_back(CONTINUOUS_INTEGRATION_BUILD);
        arguments.emplace_back(NO_SOURCE_LINK);
        arguments.push_back("-p:CustomAfterMicrosoftCommonTargets=" + property_value(sourceRootsTargets));
    }

    /// <summary>
    /// The publish of settings.bootstrapProject into 'managedDirectory' (export step 3 from an engine source tree).
    /// 'artifacts' and 'pivot' are the escaped --artifacts-path value and the ArtifactsPivots property.
    /// </summary>
    [[nodiscard]] std::vector<std::string> publish_command(
      const export_settings &settings,
      const std::filesystem::path &managedDirectory,
      const std::filesystem::path &sourceRootsTargets,
      const std::string &artifacts,
      const std::string &pivot,
      const scripting_settings &scripting
    ) {
        const bool selfContained = scripting.exportMode == script_export_mode::SELF_CONTAINED;
        std::vector<std::string> publish = {
            "publish",
            utf8(settings.bootstrapProject),
            "-c",
            "Release",
            "-o",
            property_value(managedDirectory),
            "--self-contained",
            selfContained ? "true" : "false",
            "--artifacts-path",
            artifacts,
            pivot,
        };
        map_source_roots(publish, sourceRootsTargets);
        if (!settings.runtimeIdentifier.empty()) {
            publish.push_back("-r");
            publish.push_back(settings.runtimeIdentifier);
        }
        // hostfxr loads Conjure.Bootstrap.dll and never starts the apphost the SDK writes next to it.
        if (!selfContained) {
            publish.emplace_back("-p:UseAppHost=false");
        }
        if (!scripting.exportDebugSymbols) {
            strip_debug_symbols(publish);
        }
        return publish;
    }

    /// <summary>
    /// 'character' with an ASCII capital letter turned into its small letter; every other character unchanged.
    /// </summary>
    [[nodiscard]] constexpr native_char lower_ascii(native_char character) noexcept {
        const bool upper = character >= static_cast<native_char>('A') && character <= static_cast<native_char>('Z');
        return upper ? static_cast<native_char>(character + ('a' - 'A')) : character;
    }

    /// <summary>
    /// The part of the file name 'name' before a final ".xml" (ASCII case ignored); nothing when the name does not
    /// end in it or nothing comes before it.
    /// </summary>
    [[nodiscard]] std::optional<native_view> documentation_stem(native_view name) noexcept {
        if (name.size() <= DOCUMENTATION_EXTENSION.size()) {
            return std::nullopt;
        }
        const usize stemSize = name.size() - DOCUMENTATION_EXTENSION.size();
        if (!matches_ascii_ignoring_case(name.substr(stemSize), DOCUMENTATION_EXTENSION)) {
            return std::nullopt;
        }
        return name.substr(0, stemSize);
    }

    /// <summary>
    /// True when 'files' holds a regular file named 'stem' followed by ".dll", ASCII case ignored in both parts.
    /// </summary>
    [[nodiscard]] bool has_assembly(const std::vector<listed_file> &files, native_view stem) noexcept {
        for (const listed_file &file : files) {
            const native_view name = file.name.native();
            if (!file.regular || name.size() != stem.size() + ASSEMBLY_EXTENSION.size()) {
                continue;
            }
            const bool sameStem = same_ignoring_ascii_case(name.substr(0, stem.size()), stem);
            if (sameStem && matches_ascii_ignoring_case(name.substr(stem.size()), ASSEMBLY_EXTENSION)) {
                return true;
            }
        }
        return false;
    }

    /// <summary>
    /// The names of everything directly in 'folder', each with whether it is a regular file (an entry whose status
    /// cannot be read counts as none). A folder that cannot be listed is IO_FAILURE naming it.
    /// </summary>
    [[nodiscard]] core::result<std::vector<listed_file>> list_folder(const std::filesystem::path &folder) {
        std::vector<listed_file> files = {};
        std::error_code error = {};
        // The explicit iterator: the range-for increments with the throwing operator++ (CONVENTIONS 3).
        std::filesystem::directory_iterator walker(core::native_walk_root(folder), error);
        const std::filesystem::directory_iterator end = {};
        while (!error && walker != end) {
            std::error_code status = {};
            listed_file file = {};
            file.name = walker->path().filename();
            file.regular = walker->is_regular_file(status) && !status;
            files.push_back(std::move(file));
            walker.increment(error);
        }
        if (error) {
            return core::error(
              core::error_code::IO_FAILURE,
              std::format("cannot read '{}': {}", display(folder), core::system_error_message(error))
            );
        }
        return files;
    }
}


/*===========================================================================*/
/*===========================================================================*/
// Constructors and destructors

managed_export_staging::managed_export_staging(std::filesystem::path directory) noexcept :
    mDirectory(std::move(directory)) {}

managed_export_staging::~managed_export_staging() {
    if (mDirectory.empty()) {
        return;
    }
    std::error_code error = {};
    std::filesystem::remove_all(core::native_walk_root(mDirectory), error);
    if (error) {
        CONJURE_LOG_WARN(
          LOG_ENGINE,
          "export: could not remove the MSBuild staging directory '{}': {}",
          display(mDirectory),
          core::system_error_message(error)
        );
    }
}

managed_export_staging::managed_export_staging(managed_export_staging &&other) noexcept :
    mDirectory(std::exchange(other.mDirectory, std::filesystem::path())) {}

managed_export_staging &managed_export_staging::operator=(managed_export_staging &&other) noexcept {
    if (this == &other) {
        return *this;
    }
    managed_export_staging released(std::move(*this));
    mDirectory = std::exchange(other.mDirectory, std::filesystem::path());
    return *this;
}


/*===========================================================================*/
/*===========================================================================*/
// Public functions

core::result<managed_export_staging> managed_export_staging::create(const std::filesystem::path &directory) {
    std::error_code error = {};
    const bool created = std::filesystem::create_directory(core::native_path(directory), error);
    if (error) {
        return core::error(
          core::error_code::IO_FAILURE,
          std::format("cannot create '{}': {}", display(directory), core::system_error_message(error))
        );
    }
    if (!created) {
        return core::error(
          core::error_code::ALREADY_EXISTS,
          std::format("'{}' already exists", display(directory))
        );
    }

    // Owned from here on: a failed write below removes the directory again.
    managed_export_staging staging(directory);
    const std::filesystem::path file = staging.source_roots_targets();
    std::ofstream stream(core::native_path(file), std::ios::binary | std::ios::trunc);
    const std::string_view targets = managed_build_targets();
    stream.write(targets.data(), static_cast<std::streamsize>(targets.size()));
    stream.close();
    if (!stream) {
        return core::error(core::error_code::IO_FAILURE, std::format("cannot write '{}'", display(file)));
    }
    return staging;
}

std::filesystem::path managed_export_staging::source_roots_targets() const {
    return mDirectory / BUILD_TARGETS_FILE_NAME;
}

std::filesystem::path managed_export_staging::artifacts_directory() const {
    return mDirectory / STAGING_ARTIFACTS;
}

std::filesystem::path managed_export_staging::compiled_scripts() const {
    return mDirectory / COMPILED_SCRIPTS_FILE_NAME;
}

std::vector<std::pair<std::string, std::string>> conjure::engine::managed_export_environment() {
    return {{"DOTNET_CLI_TELEMETRY_OPTOUT", "1"}, {"DOTNET_NOLOGO", "1"}, {"MSBUILDNODEREUSE", "0"}};
}

std::vector<std::vector<std::string>> conjure::engine::managed_export_commands(
  const export_settings &settings,
  const scripting_settings &scripting,
  const std::filesystem::path &managedDirectory,
  const std::filesystem::path &sourceRootsTargets,
  const std::filesystem::path &artifactsDirectory,
  const std::filesystem::path &prebuiltSdkDirectory,
  const script_check &scripts
) {
    // MSBuild resolves a relative property value against the directory of each project it builds, while dotnet
    // resolves -o against its working directory: relative paths would send ConjureManagedDir, the import and the
    // intermediates to a folder other than the one meant (the editor's script.compile had that defect, code sweep
    // F084).
    CONJURE_ASSERT(managedDirectory.is_absolute(), "managed_export_commands: the managed directory must be absolute");
    CONJURE_ASSERT(
      sourceRootsTargets.is_absolute(),
      "managed_export_commands: the source roots file must be absolute"
    );
    CONJURE_ASSERT(
      artifactsDirectory.is_absolute(),
      "managed_export_commands: the artifacts directory must be absolute"
    );
    CONJURE_ASSERT(
      prebuiltSdkDirectory.empty() || prebuiltSdkDirectory.is_absolute(),
      "managed_export_commands: the prebuilt SDK directory must be absolute"
    );
    const bool selfContained = scripting.exportMode == script_export_mode::SELF_CONTAINED;
    const std::string pivot = std::format(
      "-p:ArtifactsPivots={}{}{}{}",
      EXPORT_PIVOT_PREFIX,
      selfContained ? "self_contained" : "framework_dependent",
      settings.runtimeIdentifier.empty() ? "" : "_",
      settings.runtimeIdentifier
    );
    const std::string artifacts = property_value(artifactsDirectory);
    std::vector<std::vector<std::string>> commands = {};
    // Owner decision OWN-INSTALL: an installed editor has no bootstrap project to publish. The pipeline copies the
    // prebuilt SDK into the managed directory instead, and only the game's scripts are built, against that SDK.
    const bool prebuilt = !prebuiltSdkDirectory.empty();
    if (!prebuilt) {
        commands.push_back(
          publish_command(settings, managedDirectory, sourceRootsTargets, artifacts, pivot, scripting)
        );
    }
    if (settings.scriptsProject.empty()) {
        return commands;
    }
    std::vector<std::string> build = {
        "build",
        utf8(settings.scriptsProject),
        "-c",
        "Release",
        "-o",
        property_value(managedDirectory),
        "--artifacts-path",
        artifacts,
        pivot,
        // Follow-up FU-MANAGEDDIR: the game template (managed/Conjure.Templates/Game/Game.csproj, which the editor's
        // script.create writes into a project) references Conjure.Managed.dll through this property and stops the
        // build without it. The publish above wrote the dll into the managed directory; with a prebuilt SDK the build
        // references it where it was installed.
        "-p:ConjureManagedDir=" + property_value(prebuilt ? prebuiltSdkDirectory : managedDirectory),
        "-p:EnableDynamicLoading=true",
    };
    if (!scripts.assetsFolder.empty()) {
        build.push_back("-p:ConjureAssetsDir=" + property_value(std::filesystem::path(
          std::u8string(scripts.assetsFolder.begin(), scripts.assetsFolder.end())
        )));
        build.push_back("-p:ConjureBuildList=" + property_value(scripts.compiledList));
    }
    map_source_roots(build, sourceRootsTargets);
    if (!scripting.exportDebugSymbols) {
        strip_debug_symbols(build);
    }
    commands.push_back(std::move(build));
    return commands;
}

bool conjure::engine::matches_ascii_ignoring_case(native_view name, std::string_view expected) noexcept {
    if (name.size() != expected.size()) {
        return false;
    }
    for (usize index = 0; index < name.size(); ++index) {
        if (lower_ascii(name[index]) != lower_ascii(static_cast<native_char>(expected[index]))) {
            return false;
        }
    }
    return true;
}

bool conjure::engine::same_ignoring_ascii_case(native_view left, native_view right) noexcept {
    if (left.size() != right.size()) {
        return false;
    }
    for (usize index = 0; index < left.size(); ++index) {
        if (lower_ascii(left[index]) != lower_ascii(right[index])) {
            return false;
        }
    }
    return true;
}

bool conjure::engine::is_managed_documentation_file(
  const std::filesystem::path &folder,
  const std::filesystem::path &name
) {
    const std::filesystem::path fileName = name.filename();
    const std::optional<native_view> stem = documentation_stem(fileName.native());
    if (!stem.has_value()) {
        return false;
    }
    const core::result<std::vector<listed_file>> listed = list_folder(folder);
    if (!listed.has_value()) {
        return false;
    }
    return has_assembly(listed.value(), *stem);
}

core::result<std::vector<std::filesystem::path>> conjure::engine::managed_documentation_files(
  const std::filesystem::path &folder
) {
    const core::result<std::vector<listed_file>> listed = list_folder(folder);
    if (!listed.has_value()) {
        return listed.get_error();
    }
    const std::vector<listed_file> &files = listed.value();
    std::vector<std::filesystem::path> documentation = {};
    for (const listed_file &file : files) {
        if (!file.regular) {
            continue;
        }
        const std::optional<native_view> stem = documentation_stem(file.name.native());
        if (stem.has_value() && has_assembly(files, *stem)) {
            documentation.push_back(file.name);
        }
    }
    return documentation;
}

core::result<void> conjure::engine::remove_managed_documentation_files(const std::filesystem::path &folder) {
    const core::result<std::vector<std::filesystem::path>> listed = managed_documentation_files(folder);
    if (!listed.has_value()) {
        return listed.get_error();
    }
    for (const std::filesystem::path &name : listed.value()) {
        const std::filesystem::path path = folder / name;
        std::error_code error = {};
        std::filesystem::remove(core::native_path(path), error);
        if (error) {
            return core::error(
              core::error_code::IO_FAILURE,
              std::format("cannot remove '{}': {}", display(path), core::system_error_message(error))
            );
        }
    }
    return core::result<void>::success();
}
