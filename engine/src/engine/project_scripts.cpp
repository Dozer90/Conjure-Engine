#include "conjure/engine/project_scripts.h"

#include "engine/managed_build_targets.h"

#include "conjure/core/assert.h"
#include "conjure/core/error.h"
#include "conjure/core/hash.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/native_path.h"
#include "conjure/core/string_utils.h"

#include <algorithm>
#include <cstddef>
#include <format>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <system_error>
#include <utility>

namespace {
    using namespace conjure;
    using namespace conjure::engine;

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

    [[nodiscard]] std::string generic_utf8(const std::filesystem::path &path) {
        const std::u8string text = path.generic_u8string();
        return std::string(text.begin(), text.end());
    }

    [[nodiscard]] std::filesystem::path path_of(std::string_view text) {
        return std::filesystem::path(std::u8string(text.begin(), text.end()));
    }

    [[nodiscard]] std::string note_name(const std::filesystem::path &projectRoot, const std::filesystem::path &file) {
        const std::filesystem::path normal = file.lexically_normal();
        const std::filesystem::path relative = normal.lexically_relative(projectRoot.lexically_normal());
        const bool isBelow = !relative.empty() && *relative.begin() != std::filesystem::path("..");
        return generic_utf8(isBelow ? relative : normal);
    }

    [[nodiscard]] std::filesystem::path file_of(const std::filesystem::path &projectRoot, std::string_view noteName) {
        const std::filesystem::path path = path_of(noteName);
        return path.is_absolute() ? path : projectRoot / path;
    }

    [[nodiscard]] core::result<std::vector<std::byte>> read_bytes(const std::filesystem::path &file) {
        core::vfs::native_file_system folder(file.parent_path(), true);
        return folder.read_file(generic_utf8(file.filename()));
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

std::string_view conjure::engine::managed_build_targets() noexcept {
    return detail::MANAGED_BUILD_TARGETS;
}

core::result<void> conjure::engine::write_managed_build_targets(const std::filesystem::path &file) {
    const std::span<const std::byte> text = std::as_bytes(std::span(managed_build_targets()));
    const core::result<std::vector<std::byte>> present = read_bytes(file);
    if (present.has_value() && std::equal(text.begin(), text.end(), present.value().begin(), present.value().end())) {
        return {};
    }
    return core::vfs::write_native_file_atomic(file, text);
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
