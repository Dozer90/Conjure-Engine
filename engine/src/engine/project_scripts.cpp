#include "conjure/engine/project_scripts.h"

#include "engine/game_project_template.h"
#include "engine/managed_build_targets.h"

#include "conjure/assets/asset_database.h"
#include "conjure/core/assert.h"
#include "conjure/core/error.h"
#include "conjure/core/hash.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/native_path.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/core/vfs/path_utils.h"

#include <algorithm>
#include <cstddef>
#include <format>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <system_error>
#include <utility>

namespace {
    using namespace conjure;
    using namespace conjure::engine;

    constexpr std::string_view SCRIPTS_FOLDER_NAME = "scripts";
    constexpr std::string_view STATE_FOLDER_NAME = ".conjure";      // the project's folder for the editor's own files
    constexpr std::string_view BUILD_PROPS_FILE_NAME = "Conjure.props";
    constexpr std::string_view PROJECT_ASSETS_MOUNT = "assets";
    constexpr std::string_view BUILD_FOLDER_NAME = "bin";
    constexpr std::string_view INTERMEDIATE_FOLDER_NAME = "obj";
    constexpr std::string_view GAME_ASSEMBLY_FILE_NAME = "Game.dll";
    constexpr std::string_view SCRIPT_EXTENSION = ".cs";
    constexpr usize MAX_NAMED_FILES = 5;                            // in one sentence
    constexpr usize MAX_NAMED_PLACES = 3;                           // with a sentence for each

    // What a pattern in a project file matches: letters of either case on Windows only.
#if defined(_WIN32)
    constexpr bool ANY_CASE = true;
#else
    constexpr bool ANY_CASE = false;
#endif

    [[nodiscard]] std::string generic_utf8(const std::filesystem::path &path) {
        const std::u8string text = path.generic_u8string();
        return std::string(text.begin(), text.end());
    }

    [[nodiscard]] std::filesystem::path path_of(std::string_view text) {
        return std::filesystem::path(std::u8string(text.begin(), text.end()));
    }

    [[nodiscard]] bool matches(std::string_view name, std::string_view pattern) {
        return ANY_CASE ? core::str::iequals(name, pattern) : name == pattern;
    }

    [[nodiscard]] bool is_build_folder_name(std::string_view name) {
        return matches(name, BUILD_FOLDER_NAME) || matches(name, INTERMEDIATE_FOLDER_NAME);
    }

    /// <summary>
    /// A link to a script counts, as it does for MSBuild.
    /// </summary>
    [[nodiscard]] bool is_script_file(const core::vfs::native_entry &entry) {
        std::error_code ignored = {};
        return matches(generic_utf8(entry.path.extension()), SCRIPT_EXTENSION) &&
          std::filesystem::is_regular_file(core::native_path(entry.path), ignored);
    }

    enum class build_folders : u8 {
        AT_THE_TOP,     // where the project file of the old scripts folder kept them
        ANYWHERE,
    };

    struct found_scripts {
        std::vector<std::filesystem::path> scripts = {};
        std::vector<std::filesystem::path> folderLinks = {};    // none is followed
    };

    /// <summary>
    /// Every C# file below 'folder' in no order, without those in bin and obj where 'skipped' names them.
    /// </summary>
    [[nodiscard]] core::result<found_scripts> walk_scripts(
      const std::filesystem::path &folder,
      unreadable_folders unreadable,
      build_folders skipped
    ) {
        found_scripts found = {};
        std::error_code ignored = {};
        if (!std::filesystem::is_directory(core::native_path(folder), ignored)) {
            return found;
        }
        std::vector<std::filesystem::path> open = {folder};
        while (!open.empty()) {
            const std::filesystem::path current = std::move(open.back());
            open.pop_back();
            const auto entries = core::vfs::list_native_directory(current);
            if (!entries.has_value()) {
                if (unreadable == unreadable_folders::SKIP) {
                    continue;
                }
                return core::error(
                  core::error_code::IO_FAILURE,
                  std::format("cannot list '{}': {}", generic_utf8(folder), entries.get_error().message())
                );
            }
            for (const core::vfs::native_entry &entry : entries.value()) {
                const bool isFolder = entry.kind == core::vfs::native_entry_kind::DIRECTORY;
                const bool isFolderLink = entry.kind == core::vfs::native_entry_kind::LINK &&
                  std::filesystem::is_directory(core::native_path(entry.path), ignored);
                if (isFolder || isFolderLink) {
                    const bool isSkipped = (skipped == build_folders::ANYWHERE || current == folder) &&
                      is_build_folder_name(generic_utf8(entry.path.filename()));
                    if (!isSkipped) {
                        (isFolder ? open : found.folderLinks).push_back(entry.path);
                    }
                } else if (is_script_file(entry)) {
                    found.scripts.push_back(entry.path);
                }
            }
        }
        return found;
    }

    /// <summary>
    /// True when a build that follows the linked folder 'link' would find a script in it.
    /// </summary>
    [[nodiscard]] bool leads_to_scripts(const std::filesystem::path &link) {
        std::set<std::filesystem::path> seen = {};
        std::vector<std::filesystem::path> open = {link};
        while (!open.empty()) {
            const std::filesystem::path current = std::move(open.back());
            open.pop_back();
            std::error_code ignored = {};
            // A link in there may lead back to a folder above it.
            if (!seen.insert(core::canonical_path(current, ignored)).second) {
                continue;
            }
            const core::result<found_scripts> found =
              walk_scripts(current, unreadable_folders::SKIP, build_folders::ANYWHERE);
            if (!found.has_value()) {
                continue;
            }
            if (!found.value().scripts.empty()) {
                return true;
            }
            open.insert(open.end(), found.value().folderLinks.begin(), found.value().folderLinks.end());
        }
        return false;
    }

    /// <summary>
    /// What is wrong with the name of a file or folder on the way to a script; empty for a name every system can store
    /// and an asset path can hold.
    /// </summary>
    [[nodiscard]] std::string name_problem(std::string_view name) {
        const usize letter = name.find_first_of("#\\:*?\"<>|");    // '#' begins a sub-asset's name
        if (letter != std::string_view::npos) {
            return std::format("{} isn't allowed", name[letter]);
        }
        if (name.empty() || core::vfs::path_utils::is_portable_name(name)) {
            return {};
        }
        if (name.ends_with('.') || name.ends_with(' ')) {
            return std::format("a name can't end with a {}", name.ends_with('.') ? "dot" : "space");
        }
        const bool holdsControl = std::ranges::any_of(name, [](char character) {
            const unsigned char value = static_cast<unsigned char>(character);
            return value < 0x20 || value == 0x7F;
        });
        return holdsControl ? std::string("it holds a control character")
                            : std::format("Windows keeps the name {} for itself", name);
    }

    /// <summary>
    /// 'text' for an attribute or element of an MSBuild file, where it stands for itself.
    /// </summary>
    [[nodiscard]] std::string msbuild_text(std::string_view text) {
        std::string escaped = {};
        for (const char letter : text) {
            switch (letter) {
                case '%':
                    escaped += "%25";
                    break;
                case '$':
                    escaped += "%24";
                    break;
                case '@':
                    escaped += "%40";
                    break;
                case ';':
                    escaped += "%3B";
                    break;
                case '&':
                    escaped += "&amp;";
                    break;
                case '<':
                    escaped += "&lt;";
                    break;
                case '>':
                    escaped += "&gt;";
                    break;
                case '"':
                    escaped += "&quot;";
                    break;
                default:
                    escaped += letter;
                    break;
            }
        }
        return escaped;
    }

    /// <summary>
    /// What a build does with the script at 'relativePath', which ends in .cs in some spelling.
    /// </summary>
    [[nodiscard]] script_use use_of(std::string_view relativePath) {
        usize start = 0;
        for (usize end = relativePath.find('/'); end != std::string_view::npos; end = relativePath.find('/', start)) {
            if (is_build_folder_name(relativePath.substr(start, end - start))) {
                return script_use::IN_BUILD_FOLDER;
            }
            start = end + 1;
        }
        return ANY_CASE || relativePath.ends_with(SCRIPT_EXTENSION)
          ? script_use::COMPILED
          : script_use::ENDING_NOT_LOWER_CASE;
    }

    // The two kinds of lines managed_build.targets writes.
    constexpr std::string_view SCRIPT_LINE = "script ";
    constexpr std::string_view REFERENCE_LINE = "reference ";

    // The SDK's assemblies that Game.csproj references.
    constexpr std::string_view CONJURE_ASSEMBLIES[] = {"Conjure.Managed.dll", "Conjure.Ui.dll"};

    constexpr std::string_view BUILD_NOTE_FILE_NAME = "build.json";
    constexpr u32 BUILD_NOTE_VERSION = 1;

    // What MSBuild and NuGet look for in the project's folder and every folder above it. Linux tells the three
    // spellings NuGet accepts apart.
    constexpr std::string_view PROJECT_FOLDER_FILES[] = {
        "Directory.Build.props", "Directory.Build.targets", "Directory.Build.rsp", "Directory.Packages.props",
        "NuGet.config", "NuGet.Config", "nuget.config", "packages.lock.json", "global.json",
    };

    /// <summary>
    /// The hashes of files by the name the note gives each: relative to the project's folder below it, else absolute.
    /// </summary>
    using hashes_by_name = std::map<std::string, u64>;

    [[nodiscard]] std::filesystem::path file_of(const std::filesystem::path &projectRoot, std::string_view noteName) {
        const std::filesystem::path path = path_of(noteName);
        return path.is_absolute() ? path : projectRoot / path;
    }

    [[nodiscard]] core::result<std::vector<std::byte>> read_bytes(const std::filesystem::path &file) {
        core::vfs::native_file_system folder(file.parent_path(), true);
        return folder.read_file(generic_utf8(file.filename()));
    }

    [[nodiscard]] core::result<void> write_if_changed(const std::filesystem::path &file, std::string_view text) {
        const std::span<const std::byte> bytes = std::as_bytes(std::span(text));
        const core::result<std::vector<std::byte>> present = read_bytes(file);
        if (present.has_value() && std::ranges::equal(bytes, present.value())) {
            return {};
        }
        return core::vfs::write_native_file_atomic(file, bytes);
    }

    constexpr std::string_view PROPS_START =
      "<Project>\n"
      "  <!-- Written by the Conjure editor. Game.csproj reads it, so an IDE finds Conjure's DLLs. -->\n"
      "  <PropertyGroup Condition=\"'$(ConjureManagedDir)' == ''\">\n"
      "    <ConjureManagedDir>";
    constexpr std::string_view PREVIOUS_PROPS_END = "</ConjureManagedDir>\n  </PropertyGroup>\n</Project>\n";
    constexpr std::string_view ENABLED_PROPS_END =
      "</ConjureManagedDir>\n"
      "  </PropertyGroup>\n"
      "  <PropertyGroup>\n"
      "    <WarningsNotAsErrors>$(WarningsNotAsErrors);CS0108</WarningsNotAsErrors>\n"
      "  </PropertyGroup>\n"
      "</Project>\n";
    constexpr std::string_view PROPS_END =
      "</ConjureManagedDir>\n"
      "  </PropertyGroup>\n"
      "  <PropertyGroup>\n"
      "    <WarningsNotAsErrors>$(WarningsNotAsErrors);CS0108;CS8981</WarningsNotAsErrors>\n"
      "  </PropertyGroup>\n"
      "</Project>\n";

    /// <summary>
    /// Opening a project may replace our own old SDK path. Never follow a link below the project or overwrite
    /// someone's MSBuild additions, even when they left our generated comment in place.
    /// </summary>
    [[nodiscard]] core::result<bool> script_props_need_write(
      const std::filesystem::path &file,
      std::string_view wanted
    ) {
        using kind = core::vfs::native_entry_kind;
        const std::filesystem::path scripts = file.parent_path();
        for (const auto &path : {scripts.parent_path(), scripts, file}) {
            const auto entry = core::vfs::native_kind_of(path);
            if (!entry.has_value()) {
                if (entry.get_error().generic_code() == core::error_code::NOT_FOUND) {
                    return true;
                }
                return entry.get_error();
            }
            if (entry.value() != (path == file ? kind::REGULAR_FILE : kind::DIRECTORY)) {
                return core::error(
                  core::error_code::IO_FAILURE,
                  std::format("cannot write Conjure.props through '{}'", generic_utf8(path))
                );
            }
        }

        // A foreign file could be very large. Even a 32K path expanded into XML entities fits this limit.
        constexpr u64 MAX_PROPS_BYTES = 256 * 1024;
        core::vfs::native_file_system folder(scripts, true);
        CONJURE_TRY_ASSIGN(const auto input, folder.open_read(BUILD_PROPS_FILE_NAME));
        const auto preserve = [&file]() {
            return core::error(
              core::error_code::IO_FAILURE,
              std::format("left '{}' alone because it changed or has another name", generic_utf8(file))
            );
        };
        if (input->size() > MAX_PROPS_BYTES) {
            return preserve();
        }
        std::string previous(static_cast<usize>(input->size()), '\0');
        CONJURE_TRY_ASSIGN(const usize read, input->read_at(0, std::as_writable_bytes(std::span(previous))));
        if (read != previous.size()) {
            return preserve();
        }
        if (previous == wanted) {
            return false;
        }
        std::string_view value(previous);
        // Recognise only the generated wrappers, including the original and the Enabled-only version.
        auto end = PROPS_END;
        if (value.ends_with(PREVIOUS_PROPS_END)) {
            end = PREVIOUS_PROPS_END;
        } else if (value.ends_with(ENABLED_PROPS_END)) {
            end = ENABLED_PROPS_END;
        }
        if (!value.starts_with(PROPS_START) || !value.ends_with(end)) {
            return preserve();
        }
        value.remove_prefix(PROPS_START.size());
        value.remove_suffix(end.size());
        // msbuild_text escapes both markup and property expressions in the single path.
        std::error_code error = {};
        if (value.empty() || value.find_first_of("<>\"\r\n$@") != std::string_view::npos ||
            std::filesystem::hard_link_count(core::native_path(file), error) != 1 || error) {
            return preserve();
        }
        return true;
    }

    /// <summary>
    /// 'file' lies in 'folder' or below it, by its spelling.
    /// </summary>
    [[nodiscard]] bool lies_below(const std::filesystem::path &file, const std::filesystem::path &folder) {
        const std::filesystem::path relative = file.lexically_normal().lexically_relative(folder.lexically_normal());
        return !relative.empty() && *relative.begin() != std::filesystem::path("..");
    }

    [[nodiscard]] std::string note_name(const std::filesystem::path &projectRoot, const std::filesystem::path &file) {
        const std::filesystem::path normal = file.lexically_normal();
        return generic_utf8(
          lies_below(file, projectRoot) ? normal.lexically_relative(projectRoot.lexically_normal()) : normal
        );
    }

    [[nodiscard]] core::result<u64> hash_file(const std::filesystem::path &file) {
        CONJURE_TRY_ASSIGN(const std::vector<std::byte> bytes, read_bytes(file));
        return core::hash::fnv1a64(bytes);
    }

    [[nodiscard]] std::optional<core::vfs::native_file_identity> state_of(const std::filesystem::path &file) {
        const core::result<core::vfs::native_file_identity> identity = core::vfs::identify_native_file(file);
        return identity.has_value() ? std::optional(identity.value()) : std::nullopt;
    }

    /// <summary>
    /// False when the file of 'input' was written, replaced or removed since it was hashed.
    /// </summary>
    [[nodiscard]] bool is_untouched(const script_build_input &input) {
        if (!input.state.has_value()) {
            return true;
        }
        const std::optional<core::vfs::native_file_identity> now = state_of(input.path);
        return now.has_value() && now->same_file_and_time(*input.state);
    }

    [[nodiscard]] core::result<script_build_input> hash_input(const std::filesystem::path &file) {
        const std::optional<core::vfs::native_file_identity> state = state_of(file);
        const core::result<u64> hash = hash_file(file);
        if (!hash.has_value()) {
            return core::error(
              core::error_code::IO_FAILURE,
              std::format("cannot read '{}': {}", generic_utf8(file), hash.get_error().message())
            );
        }
        return script_build_input{file, hash.value(), state};
    }

    [[nodiscard]] hashes_by_name by_name(
      const std::filesystem::path &projectRoot,
      std::span<const script_build_input> inputs
    ) {
        hashes_by_name hashes = {};
        for (const script_build_input &input : inputs) {
            hashes[note_name(projectRoot, input.path)] = input.hash;
        }
        return hashes;
    }

    [[nodiscard]] std::string hash_text(u64 hash) {
        return std::format("{:016x}", hash);
    }

    [[nodiscard]] core::json::document hashes_document(const hashes_by_name &hashes) {
        core::json::document document = core::json::document::object();
        for (const auto &[name, hash] : hashes) {
            document.set(name, hash_text(hash));
        }
        return document;
    }

    [[nodiscard]] std::optional<hashes_by_name> read_hashes(const core::json::value &object) {
        if (!object.is_object()) {
            return std::nullopt;
        }
        hashes_by_name hashes = {};
        for (const auto &[name, item] : object.members()) {
            const std::optional<u64> hash = core::str::parse_integer<u64>(item.as_string(), 16);
            if (!hash.has_value()) {
                return std::nullopt;
            }
            hashes.emplace(std::string(name), *hash);
        }
        return hashes;
    }

    [[nodiscard]] std::filesystem::path note_beside(const std::filesystem::path &assembly) {
        return assembly.parent_path() / std::filesystem::path(BUILD_NOTE_FILE_NAME);
    }

    struct build_note {
        u64 assemblyHash = 0;
        hashes_by_name scripts = {};
        hashes_by_name projectFiles = {};
        hashes_by_name references = {};
    };

    /// <summary>
    /// Nothing for a note that is missing, damaged or of another version.
    /// </summary>
    [[nodiscard]] std::optional<build_note> read_note(const std::filesystem::path &file) {
        const core::result<core::json::document> document = core::json::document::parse_file(file);
        if (!document.has_value() || !document.value().root().is_object()) {
            return std::nullopt;
        }
        const core::json::value root = document.value().root();
        const std::optional<u64> assembly = core::str::parse_integer<u64>(root["assembly"].as_string(), 16);
        std::optional<hashes_by_name> scripts = read_hashes(root["scripts"]);
        std::optional<hashes_by_name> projectFiles = read_hashes(root["project_files"]);
        std::optional<hashes_by_name> references = read_hashes(root["references"]);
        if (root["schema_version"].as_u64() != BUILD_NOTE_VERSION || !assembly.has_value() || !scripts.has_value() ||
            !projectFiles.has_value() || !references.has_value()) {
            return std::nullopt;
        }
        return build_note{*assembly, std::move(*scripts), std::move(*projectFiles), std::move(*references)};
    }

    /// <summary>
    /// The hashes now of files that were there a moment ago. One that cannot be read has none.
    /// </summary>
    using current_hashes = std::map<std::string, std::optional<u64>>;

    [[nodiscard]] std::optional<u64> hash_if_readable(const std::filesystem::path &file) {
        const core::result<u64> hash = hash_file(file);
        return hash.has_value() ? std::optional<u64>(hash.value()) : std::nullopt;
    }

    /// <summary>
    /// The file a reference of a note stands for now. An updated editor may lie in another folder, and the scripts run
    /// with its DLLs, not with those the build was made with.
    /// </summary>
    [[nodiscard]] std::filesystem::path reference_in_use(
      const std::filesystem::path &projectRoot,
      std::string_view noteName,
      const std::filesystem::path &managedFolder
    ) {
        const std::filesystem::path noted = path_of(noteName);
        const std::filesystem::path name = noted.filename();
        const bool isOfConjure =
          std::any_of(std::begin(CONJURE_ASSEMBLIES), std::end(CONJURE_ASSEMBLIES), [&name](std::string_view assembly) {
              return name == std::filesystem::path(assembly);
          });
        // A copy in the project, noted by its relative path, is the person's own choice: a build wouldn't replace it.
        if (!isOfConjure || !noted.is_absolute() || managedFolder.empty()) {
            return file_of(projectRoot, noteName);
        }
        return managedFolder / name;
    }

    void add_changes(
      const std::filesystem::path &projectRoot,
      const hashes_by_name &noted,
      const current_hashes &current,
      script_build_changes &changes
    ) {
        for (const auto &[name, hash] : current) {
            const auto before = noted.find(name);
            if (before == noted.end()) {
                changes.added.push_back(file_of(projectRoot, name));
            } else if (!hash.has_value() || *hash != before->second) {
                changes.changed.push_back(file_of(projectRoot, name));
            }
        }
        for (const auto &[name, hash] : noted) {
            if (!current.contains(name)) {
                changes.removed.push_back(file_of(projectRoot, name));
            }
        }
    }
}

core::result<std::string> conjure::engine::script_assets_folder(
  const std::filesystem::path &projectRoot,
  const std::filesystem::path &assetsRoot
) {
    const std::filesystem::path assets = (projectRoot / assetsRoot).lexically_normal();
    std::string folder = generic_utf8(assets.lexically_relative(projectRoot.lexically_normal()));
    while (folder.ends_with('/')) {
        folder.pop_back();
    }
    if (folder.empty() || folder == "." || folder == ".." || folder.starts_with("../")) {
        return core::error(
          core::error_code::INVALID_STATE,
          std::format(
            "Scripts need an assets folder inside the project folder. project.json sets assets_root to '{}'.",
            generic_utf8(assetsRoot)
          )
        );
    }
    return folder;
}

std::filesystem::path conjure::engine::default_scripts_folder(const std::filesystem::path &assetsDirectory) {
    return assetsDirectory / std::filesystem::path(SCRIPTS_FOLDER_NAME);
}

std::filesystem::path conjure::engine::old_scripts_folder(const std::filesystem::path &projectRoot) {
    return projectRoot / std::filesystem::path(SCRIPTS_FOLDER_NAME);
}

std::filesystem::path conjure::engine::game_project_file(const std::filesystem::path &projectRoot) {
    return projectRoot / std::filesystem::path(GAME_PROJECT_FILE_NAME);
}

std::string conjure::engine::game_project_text(std::string_view assetsFolder) {
    return core::str::replace_all(
      detail::GAME_PROJECT_TEMPLATE,
      "assets/**/",
      std::format("{}/**/", msbuild_text(assetsFolder))
    );
}

core::result<bool> conjure::engine::write_missing_game_project(
  const std::filesystem::path &projectRoot,
  std::string_view assetsFolder
) {
    const std::filesystem::path file = game_project_file(projectRoot);
    std::error_code ignored = {};
    // symlink_status: a link whose target is gone is still the person's file.
    const std::filesystem::file_status status = std::filesystem::symlink_status(core::native_path(file), ignored);
    if (std::filesystem::exists(status)) {
        return false;
    }
    const std::string text = game_project_text(assetsFolder);
    CONJURE_TRY(core::vfs::write_native_file_atomic(file, std::as_bytes(std::span(text))));
    return true;
}

std::filesystem::path conjure::engine::script_artifacts_folder(const std::filesystem::path &projectRoot) {
    return projectRoot / std::filesystem::path(STATE_FOLDER_NAME) / std::filesystem::path(SCRIPTS_FOLDER_NAME);
}

std::filesystem::path conjure::engine::script_build_folder(
  const std::filesystem::path &projectRoot,
  std::string_view configuration
) {
    return script_artifacts_folder(projectRoot) / std::filesystem::path(BUILD_FOLDER_NAME) /
      std::filesystem::path(configuration);
}

std::filesystem::path conjure::engine::built_game_assembly(
  const std::filesystem::path &projectRoot,
  std::string_view configuration
) {
    return script_build_folder(projectRoot, configuration) / std::filesystem::path(GAME_ASSEMBLY_FILE_NAME);
}

core::result<void> conjure::engine::write_script_build_props(
  const std::filesystem::path &projectRoot,
  const std::filesystem::path &managedDirectory
) {
    const std::filesystem::path file = script_artifacts_folder(projectRoot) / BUILD_PROPS_FILE_NAME;
    const std::string path = msbuild_text(generic_utf8(managedDirectory));
    const std::string text = std::format("{}{}{}", PROPS_START, path, PROPS_END);
    CONJURE_TRY_ASSIGN(const bool changed, script_props_need_write(file, text));
    if (!changed) {
        return {};
    }
    return core::vfs::write_native_file_atomic(file, std::as_bytes(std::span(text)));
}

std::vector<project_script> conjure::engine::find_project_scripts(
  const assets::asset_database &database,
  const std::filesystem::path &assetsDirectory
) {
    std::vector<project_script> scripts = {};
    const std::span<const assets::asset_mount> mounts = database.mounts();
    for (const assets::asset_record &record : database.records()) {
        const bool isScript = !record.is_sub_asset() &&
          record.status != assets::asset_record_status::MISSING_SOURCE &&
          core::str::iends_with(record.relativePath, SCRIPT_EXTENSION) &&
          mounts[record.mountIndex].name == PROJECT_ASSETS_MOUNT && !database.is_shadowed(record.id);
        if (isScript) {
            std::filesystem::path file = assetsDirectory / path_of(record.relativePath);
            // A copy that brought its .meta along and a script with a damaged .meta are compiled too.
            const u64 hash = record.sourceHash != 0 ? record.sourceHash : hash_if_readable(file).value_or(0);
            scripts.push_back({
              record.id,
              assets::make_asset_path(PROJECT_ASSETS_MOUNT, record.relativePath),
              std::move(file),
              hash,
              use_of(record.relativePath)
            });
        }
    }
    std::ranges::sort(scripts, {}, &project_script::assetPath);
    return scripts;
}

std::string_view conjure::engine::script_use_reason(script_use use) noexcept {
    switch (use) {
        case script_use::IN_BUILD_FOLDER:
            return "in a folder named bin or obj, where builds write their output";
        case script_use::ENDING_NOT_LOWER_CASE:
            return "the ending is not .cs in lower case";
        case script_use::COMPILED:
            break;
    }
    return {};
}

std::string conjure::engine::script_path_problem(std::string_view relativePath, std::string_view assetsFolder) {
    usize start = 0;
    while (start < relativePath.size()) {
        const usize end = std::min(relativePath.find('/', start), relativePath.size());
        const std::string_view name = relativePath.substr(start, end - start);
        const std::string problem = name_problem(name);
        if (!problem.empty()) {
            return std::format(
              "{}/{} has a name the project can't use: {}. Rename {}.",
              assetsFolder,
              relativePath,
              problem,
              end == relativePath.size() ? std::string("it") : std::format("the folder {}", name)
            );
        }
        start = end + 1;
    }
    if (assets::is_left_out_of_scan(relativePath)) {
        return std::format(
          "The Assets panel doesn't show {0}/{1}, because it leaves out the folder {0}/.conjure and every name with "
          ".tmp- in it. Move or rename the file.",
          assetsFolder,
          relativePath
        );
    }
    return {};
}

core::result<void> conjure::engine::check_script_places(
  const std::filesystem::path &assetsDirectory,
  std::string_view assetsFolder
) {
    CONJURE_TRY_ASSIGN(
      found_scripts found,
      walk_scripts(assetsDirectory, unreadable_folders::SKIP, build_folders::ANYWHERE)
    );
    std::ranges::sort(found.scripts);
    std::ranges::sort(found.folderLinks);
    const auto shown = [&assetsDirectory](const std::filesystem::path &file) {
        return generic_utf8(file.lexically_relative(assetsDirectory));
    };
    std::vector<std::string> problems = {};
    for (const std::filesystem::path &link : found.folderLinks) {
        if (leads_to_scripts(link)) {
            problems.push_back(std::format(
              "{0}/{1} is a link to another folder. Scripts in it don't compile. Put the files themselves into {0}/.",
              assetsFolder,
              shown(link)
            ));
        }
    }
    std::error_code ignored = {};
    const std::filesystem::path assets = core::canonical_path(assetsDirectory, ignored);
    for (const std::filesystem::path &script : found.scripts) {
        const std::string relative = shown(script);
        std::string problem = script_path_problem(relative, assetsFolder);
        if (problem.empty() && !lies_below(core::canonical_path(script, ignored), assets)) {
            problem = std::format(
              "{0}/{1} is a link to a file outside {0}/, so it doesn't compile. Put the file itself into {0}/.",
              assetsFolder,
              relative
            );
        }
        if (!problem.empty()) {
            problems.push_back(std::move(problem));
        }
    }
    if (problems.empty()) {
        return core::result<void>::success();
    }
    const usize named = std::min(problems.size(), MAX_NAMED_PLACES);
    std::string text = {};
    for (usize index = 0; index < named; ++index) {
        text += std::format("{}{}", index == 0 ? "" : " ", problems[index]);
    }
    if (named < problems.size()) {
        text += std::format(" The same goes for {} more.", problems.size() - named);
    }
    return core::error(core::error_code::INVALID_STATE, text);
}

std::string conjure::engine::name_files(std::span<const std::filesystem::path> files) {
    const usize shown = files.size() <= MAX_NAMED_FILES ? files.size() : MAX_NAMED_FILES - 1;
    std::string names = {};
    for (usize index = 0; index < shown; ++index) {
        const bool isLast = index + 1 == files.size();
        names += index == 0 ? "" : isLast ? " and " : ", ";
        names += generic_utf8(files[index].filename());
    }
    if (shown < files.size()) {
        names += std::format(" and {} more", files.size() - shown);
    }
    return names;
}

std::string conjure::engine::stray_scripts_message(
  std::span<const std::filesystem::path> strays,
  std::string_view assetsFolder
) {
    const bool isOne = strays.size() == 1;
    return std::format(
      "{} {} outside {}, so {} compiled.",
      name_files(strays),
      isOne ? "is" : "are",
      assetsFolder,
      isOne ? "it isn't" : "they aren't"
    );
}

core::result<script_build_difference> conjure::engine::compare_compiled_scripts(
  std::span<const std::filesystem::path> compiled,
  std::span<const project_script> scripts,
  const std::filesystem::path &assetsDirectory,
  std::string_view assetsFolder
) {
    std::error_code error = {};
    const std::filesystem::path assets = core::canonical_path(assetsDirectory, error);
    if (error) {
        return core::error(
          core::error_code::IO_FAILURE,
          std::format("cannot resolve '{}': {}", generic_utf8(assetsDirectory), core::system_error_message(error))
        );
    }
    std::set<std::filesystem::path> known = {};
    for (const project_script &script : scripts) {
        known.insert(core::canonical_path(script.file, error));
    }
    script_build_difference difference = {};
    std::set<std::filesystem::path> built = {};
    std::string outside = {};
    for (const std::filesystem::path &file : compiled) {
        const std::filesystem::path canonical = core::canonical_path(file, error);
        const std::filesystem::path relative = canonical.lexically_relative(assets);
        if (relative.empty() || *relative.begin() == std::filesystem::path("..")) {
            outside += std::format("{}{}", outside.empty() ? "" : ", ", generic_utf8(file));
            continue;
        }
        built.insert(canonical);
        if (!known.contains(canonical)) {
            difference.unknown.push_back(assets::make_asset_path(PROJECT_ASSETS_MOUNT, generic_utf8(relative)));
        }
    }
    if (!outside.empty()) {
        return core::error(
          core::error_code::INVALID_STATE,
          std::format(
            "The build isn't used, because a link in {0}/ leads out of it: {1}. Put the files themselves into {0}/.",
            assetsFolder,
            outside
          )
        );
    }
    for (const project_script &script : scripts) {
        if (!built.contains(core::canonical_path(script.file, error))) {
            difference.leftOut.push_back(script);
        }
    }
    return difference;
}

std::vector<std::filesystem::path> conjure::engine::find_stray_scripts(
  const std::filesystem::path &projectRoot,
  const std::filesystem::path &assetsDirectory
) {
    std::vector<std::filesystem::path> strays = {};
    core::result<found_scripts> old =
      walk_scripts(old_scripts_folder(projectRoot), unreadable_folders::SKIP, build_folders::AT_THE_TOP);
    if (old.has_value()) {
        strays = std::move(old).value().scripts;
    }
    const core::result<std::vector<core::vfs::native_entry>> beside = core::vfs::list_native_directory(projectRoot);
    if (beside.has_value()) {
        for (const core::vfs::native_entry &entry : beside.value()) {
            if (entry.kind != core::vfs::native_entry_kind::DIRECTORY && is_script_file(entry)) {
                strays.push_back(entry.path);
            }
        }
    }
    // The old folder may be a link to where the scripts are now.
    std::error_code ignored = {};
    const std::filesystem::path assets = core::canonical_path(assetsDirectory, ignored);
    std::erase_if(strays, [&assetsDirectory, &assets](const std::filesystem::path &file) {
        std::error_code unresolved = {};
        return lies_below(file, assetsDirectory) || lies_below(core::canonical_path(file, unresolved), assets);
    });
    std::ranges::sort(strays);
    return strays;
}

core::result<std::vector<std::filesystem::path>> conjure::engine::find_scripts(
  const std::filesystem::path &folder,
  unreadable_folders unreadable
) {
    CONJURE_TRY_ASSIGN(found_scripts found, walk_scripts(folder, unreadable, build_folders::ANYWHERE));
    std::ranges::sort(found.scripts);
    return std::move(found.scripts);
}

std::string_view conjure::engine::managed_build_targets() noexcept {
    return detail::MANAGED_BUILD_TARGETS;
}

core::result<void> conjure::engine::write_managed_build_targets(const std::filesystem::path &file) {
    return write_if_changed(file, managed_build_targets());
}

core::result<script_build_list> conjure::engine::read_script_build_list(const std::filesystem::path &file) {
    CONJURE_TRY_ASSIGN(const std::vector<std::byte> bytes, read_bytes(file));
    const std::string_view text(reinterpret_cast<const char *>(bytes.data()), bytes.size());
    script_build_list list = {};
    for (const std::string_view line : core::str::split_lines(text)) {
        if (line.starts_with(SCRIPT_LINE)) {
            list.scripts.push_back(path_of(line.substr(SCRIPT_LINE.size())));
        } else if (line.starts_with(REFERENCE_LINE)) {
            list.references.push_back(path_of(line.substr(REFERENCE_LINE.size())));
        } else if (!line.empty()) {
            return core::error(
              core::error_code::PARSE_FAILURE,
              std::format("'{}' holds a line that names no script and no reference: '{}'", generic_utf8(file), line)
            );
        }
    }
    return list;
}

core::result<std::vector<script_build_input>> conjure::engine::hash_script_build_inputs(
  std::span<const std::filesystem::path> files
) {
    std::vector<script_build_input> inputs = {};
    inputs.reserve(files.size());
    for (const std::filesystem::path &file : files) {
        CONJURE_TRY_ASSIGN(script_build_input input, hash_input(file));
        inputs.push_back(std::move(input));
    }
    return inputs;
}

std::vector<std::filesystem::path> conjure::engine::find_script_project_files(
  const std::filesystem::path &projectRoot
) {
    CONJURE_ASSERT(projectRoot.is_absolute(), "find_script_project_files: the project's folder must be absolute");
    const std::filesystem::path project = game_project_file(projectRoot);
    std::filesystem::path userFile = project;
    userFile += ".user";
    std::vector<std::filesystem::path> candidates = {project, userFile};
    std::filesystem::path folder = project.parent_path();
    while (true) {
        for (const std::string_view name : PROJECT_FOLDER_FILES) {
            candidates.push_back(folder / std::filesystem::path(name));
        }
        const std::filesystem::path parent = folder.parent_path();
        if (parent == folder || parent.empty()) {
            break;
        }
        folder = parent;
    }

    std::vector<std::filesystem::path> files = {};
    std::vector<core::vfs::native_file_identity> seen = {};
    for (const std::filesystem::path &candidate : candidates) {
        const core::result<core::vfs::native_file_identity> identity = core::vfs::identify_native_file(candidate);
        if (!identity.has_value()) {
            // A file that is there and cannot be looked at stays in the list, where reading it fails by name.
            const core::result<core::vfs::native_entry_kind> kind = core::vfs::native_kind_of(candidate);
            if (kind.has_value() && kind.value() == core::vfs::native_entry_kind::REGULAR_FILE) {
                files.push_back(candidate);
            }
            continue;
        }
        // Windows and macOS answer to every spelling of one NuGet.config.
        const bool isKnown = std::any_of(seen.begin(), seen.end(), [&](const core::vfs::native_file_identity &other) {
            return identity.value().same_file_and_time(other);
        });
        if (!isKnown) {
            seen.push_back(identity.value());
            files.push_back(candidate);
        }
    }
    return files;
}

std::vector<script_build_input> conjure::engine::hash_noted_references(
  const std::filesystem::path &projectRoot,
  const std::filesystem::path &assembly
) {
    std::vector<script_build_input> references = {};
    const std::optional<build_note> note = read_note(note_beside(assembly));
    if (!note.has_value()) {
        return references;
    }
    for (const auto &[name, ignored] : note->references) {
        core::result<script_build_input> input = hash_input(file_of(projectRoot, name));
        if (input.has_value()) {
            references.push_back(std::move(input).value());
        }
    }
    return references;
}

core::result<std::vector<script_build_input>> conjure::engine::hash_used_references(
  std::span<const std::filesystem::path> used,
  std::span<const script_build_input> before
) {
    std::vector<script_build_input> references = {};
    references.reserve(used.size());
    for (const std::filesystem::path &file : used) {
        const auto known = std::find_if(before.begin(), before.end(), [&file](const script_build_input &input) {
            return input.path.lexically_normal() == file.lexically_normal();
        });
        if (known != before.end()) {
            references.push_back(*known);
            continue;
        }
        CONJURE_TRY_ASSIGN(script_build_input input, hash_input(file));
        references.push_back(std::move(input));
    }
    return references;
}

std::optional<script_build_input> conjure::engine::rewritten_script_build_input(const script_build_input &input) {
    if (is_untouched(input)) {
        return std::nullopt;
    }
    core::result<script_build_input> now = hash_input(input.path);
    return now.has_value() ? std::optional<script_build_input>(std::move(now).value()) : std::nullopt;
}

core::result<void> conjure::engine::write_script_build_note(
  const std::filesystem::path &projectRoot,
  const std::filesystem::path &assembly,
  const script_build_inputs &inputs
) {
    for (const std::vector<script_build_input> *group : {&inputs.scripts, &inputs.projectFiles, &inputs.references}) {
        const auto touched = std::find_if_not(group->begin(), group->end(), &is_untouched);
        if (touched != group->end()) {
            return core::error(
              core::error_code::INVALID_STATE,
              std::format("'{}' was saved while the scripts were compiled", generic_utf8(touched->path))
            );
        }
    }
    CONJURE_TRY_ASSIGN(const script_build_input built, hash_input(assembly));
    core::json::document note = core::json::document::object();
    note.set("schema_version", BUILD_NOTE_VERSION);
    note.set("assembly", hash_text(built.hash));
    note.set("scripts", hashes_document(by_name(projectRoot, inputs.scripts)));
    note.set("project_files", hashes_document(by_name(projectRoot, inputs.projectFiles)));
    note.set("references", hashes_document(by_name(projectRoot, inputs.references)));
    return note.write_file(note_beside(assembly), true);
}

bool script_build_changes::is_current() const noexcept {
    return hasNote && !assemblyChanged && changed.empty() && added.empty() && removed.empty();
}

script_build_changes conjure::engine::compare_script_build(
  const std::filesystem::path &projectRoot,
  const std::filesystem::path &assembly,
  std::span<const script_build_input> scripts,
  const std::filesystem::path &managedFolder
) {
    script_build_changes changes = {};
    const std::optional<build_note> note = read_note(note_beside(assembly));
    if (!note.has_value()) {
        return changes;
    }
    changes.hasNote = true;
    changes.assemblyChanged = hash_if_readable(assembly) != note->assemblyHash;

    current_hashes scriptsNow = {};
    for (const script_build_input &script : scripts) {
        scriptsNow[note_name(projectRoot, script.path)] = script.hash;
    }
    current_hashes projectFilesNow = {};
    for (const std::filesystem::path &file : find_script_project_files(projectRoot)) {
        projectFilesNow[note_name(projectRoot, file)] = hash_if_readable(file);
    }
    current_hashes referencesNow = {};
    for (const auto &[name, hash] : note->references) {
        const std::filesystem::path file = reference_in_use(projectRoot, name, managedFolder);
        std::error_code ignored = {};
        if (std::filesystem::exists(core::native_path(file), ignored)) {
            referencesNow[name] = hash_if_readable(file);
        }
    }
    add_changes(projectRoot, note->scripts, scriptsNow, changes);
    add_changes(projectRoot, note->projectFiles, projectFilesNow, changes);
    add_changes(projectRoot, note->references, referencesNow, changes);
    std::sort(changes.changed.begin(), changes.changed.end());
    std::sort(changes.added.begin(), changes.added.end());
    std::sort(changes.removed.begin(), changes.removed.end());
    return changes;
}
