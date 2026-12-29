#include "editor/core/starter_content.h"

#include "editor/core/commands/command_support.h"
#include "editor/core/commands/script_files.h"
#include "editor/core/commands/starting_objects.h"
#include "editor/core/path_text.h"

#include "conjure/editor/editor_context.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/assets/asset_type_registry.h"
#include "conjure/core/hash.h"
#include "conjure/core/json/document.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/memory_file_system.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/core/vfs/path_utils.h"
#include "conjure/engine/engine_context.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/renderer.h"
#endif

#include <algorithm>
#include <format>
#include <utility>

namespace conjure::editor::starter {

    namespace {
        namespace vfs = core::vfs;
        using kind = vfs::native_entry_kind;
        using support::invalid_args;
        using support::io_error;
        using support::path_from;
        using support::shown_path;

        // Validate segments before constructing a native path, including on hosts that accept a Windows device name.
        [[nodiscard]] bool portable(std::string_view path) {
            for (const auto segment : core::str::split(path, '/')) {
                if (!vfs::path_utils::is_portable_name(segment)) {
                    return false;
                }
            }
            return true;
        }

        [[nodiscard]] core::result<std::string> installed(
          const std::filesystem::path &folder,
          std::string_view path
        ) {
            if (!portable(path)) {
                return invalid_args(std::format("Invalid starter path '{}'.", path));
            }
            auto file = folder;
            for (const auto part : core::str::split(path, '/')) {
                const auto parent = vfs::native_kind_of(file);
                if (!parent.has_value() || parent.value() != kind::DIRECTORY) {
                    return io_error(std::format("Missing or redirected starter folder '{}'.", shown_path(file)));
                }
                file /= path_from(part);
            }
            const auto leaf = vfs::native_kind_of(file);
            if (!leaf.has_value() || leaf.value() != kind::REGULAR_FILE) {
                return io_error(std::format("Missing or redirected starter file '{}'.", path));
            }
            CONJURE_TRY_ASSIGN(const auto info, vfs::identify_native_file(file));
            if (info.size > 1024 * 1024) {
                return io_error(std::format("Starter file '{}' is too large.", path));
            }
            CONJURE_TRY_ASSIGN(auto bytes, support::read_file_if_there(file));
            if (!bytes || bytes->size() != info.size) {
                return io_error(std::format("Could not read starter file '{}'.", path));
            }
            return std::move(*bytes);
        }

        [[nodiscard]] std::string_view unavailable(const item &entry) {
#if !defined(CONJURE_WITH_SCRIPTING) || !CONJURE_WITH_SCRIPTING
            if (entry.pack.empty() || entry.pack == "Scripts") {
                return "Requires an editor built with scripting.";
            }
#endif
            if (entry.pack == "Scripts") {
                return {};
            }
            if (entry.pack == "Sounds") {
                return support::NEEDS_AUDIO;
            }
            return entry.id == "first-person" ? support::NEEDS_SHAPES : support::NEEDS_RENDERER;
        }

        [[nodiscard]] bool allowed_source(std::string_view path, bool project) {
            if (path.ends_with(".meta")) {
                path.remove_suffix(5);
            }
            if (path.starts_with("assets/scripts/Starter/")) {
                return path.ends_with(".cs");
            }
            if (path.starts_with("assets/Starter/")) {
                return path.ends_with(".cmat") || path.ends_with(".wav") || path.ends_with(".jxl");
            }
            return project && path == "assets/scenes/main.scene.json";
        }

        core::result<void> read_item(
          const std::filesystem::path &folder,
          const core::json::value &row,
          item &entry
        ) {
            const bool project = entry.pack.empty();
            const auto prefix = project ? "templates/" + entry.id + "/" : std::string();
            const auto descriptor = entry.name + ".cnjr";
            const auto files = row["files"];
            if (!files.is_object() || files.size() == 0 || files.size() > 128) {
                return io_error("Invalid starter file list.");
            }
            for (const auto field : files.members()) {
                const auto path = std::string(field.key);
                if (!(project && path == descriptor) && !allowed_source(path, project)) {
                    return io_error(std::format("Unexpected starter file '{}'.", path));
                }
                CONJURE_TRY_ASSIGN(auto text, installed(folder, prefix + path));
                if (std::format("{:016x}", core::hash::fnv1a64(text)) != field.item.as_string() ||
                    !entry.files.emplace(path, std::move(text)).second) {
                    return io_error(std::format("Changed or repeated starter file '{}'.", path));
                }
            }
            if (project && (!entry.files.contains(descriptor) ||
                            !entry.files.contains("assets/scenes/main.scene.json"))) {
                return io_error("The template needs its project and main scene.");
            }
            for (const auto &[path, text] : entry.files) {
                if (path.ends_with(".meta")) {
                    if (!entry.files.contains(path.substr(0, path.size() - 5)) ||
                        !assets::parse_asset_meta(text).has_value()) {
                        return io_error(std::format("Invalid starter sidecar '{}'.", path));
                    }
                } else if (!path.ends_with(".cnjr") && !entry.files.contains(path + ".meta")) {
                    return io_error(std::format("Missing starter sidecar '{}.meta'.", path));
                }
            }
            entry.problem = unavailable(entry);
            return core::status::success();
        }

        core::result<void> read_entries(
          const std::filesystem::path &folder,
          const core::json::value &rows,
          std::string_view pack,
          catalogue &result
        ) {
            if (!rows.is_array() || rows.size() == 0 || rows.size() > 128) {
                return io_error("Invalid starter items.");
            }
            for (const auto row : rows) {
                item entry = {};
                entry.id = row["id"].as_string();
                entry.name = row["name"].as_string();
                entry.pack = pack;
                if (!vfs::path_utils::is_portable_name(entry.id) || entry.name.empty() || result.find(entry.id) ||
                    !row["requires"].is_array()) {
                    return io_error(std::format("Invalid or repeated starter item '{}'.", entry.id));
                }
                for (const auto needed : row["requires"]) {
                    entry.needs.emplace_back(needed.as_string());
                }
                const auto loaded = read_item(folder, row, entry);
                if (!loaded.has_value()) {
                    entry.problem = loaded.get_error().message();
                    entry.files.clear();
                }
                result.entries.push_back(std::move(entry));
            }
            return core::status::success();
        }

        // A bad or circular dependency disables its dependents, without losing the other packs.
        void check_needs(catalogue &all, item &entry, choices &visiting) {
            if (!entry.problem.empty()) {
                return;
            }
            if (!visiting.insert(entry.id).second) {
                entry.problem = "Circular starter dependency.";
                return;
            }
            for (const auto &name : entry.needs) {
                auto found = std::ranges::find(all.entries, name, &item::id);
                if (found == all.entries.end() || found->pack.empty()) {
                    entry.problem = std::format("Missing starter item '{}'.", name);
                    break;
                }
                check_needs(all, *found, visiting);
                if (!found->problem.empty()) {
                    entry.problem = std::format("Needs {}. {}", found->name, found->problem);
                    break;
                }
            }
            visiting.erase(entry.id);
        }

        // Materials are the pack sources that refer to other assets. Ask their real importer for its dependencies
        // on a private in-memory mount. Never bake a sky or start an import in the user's current project.
        [[nodiscard]] core::result<void> include_textures(
          editor_context &context,
          const catalogue &available,
          sources &files
        ) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            std::vector<assets::asset_id> materials = {};
            for (const auto &[path, text] : files) {
                if (path.ends_with(".cmat.meta")) {
                    CONJURE_TRY_ASSIGN(const auto meta, assets::parse_asset_meta(text));
                    materials.push_back(meta.id);
                }
            }
            if (materials.empty()) {
                return core::status::success();
            }
            auto *jobs = context.engine_context().jobs;
            if (jobs == nullptr) {
                return io_error("The starter materials cannot be checked without the import service.");
            }
            core::vfs::memory_file_system memory = {};
            assets::asset_type_registry types = {};
            assets::importer_registry importers = {};
            CONJURE_TRY(renderer::renderer::register_asset_types(types, importers));
            assets::asset_database database(memory, importers, types);
            for (const auto &entry : available.entries) {
                if (!entry.problem.empty() || (entry.pack != "Materials" && entry.pack != "Pictures")) {
                    continue;
                }
                for (const auto &[path, text] : entry.files) {
                    CONJURE_TRY(memory.create_directories(core::vfs::path_utils::parent(path)));
                    CONJURE_TRY(memory.write_text_file(path, text));
                }
            }
            CONJURE_TRY(database.add_mount("assets", "assets"));
            CONJURE_TRY(database.open("cache", "starter"));
            CONJURE_TRY(database.scan());
            CONJURE_TRY_ASSIGN(const auto imported, database.import(materials, *jobs));
            if (imported.sourcesImported != materials.size()) {
                return io_error("One of the starter materials could not be imported.");
            }
            CONJURE_TRY_ASSIGN(const auto closure, database.dependency_closure(materials));
            for (const auto &id : closure) {
                for (const auto &dependency : database.dependencies_of(id)) {
                    if (!database.find(dependency)) {
                        return io_error(std::format("Missing starter dependency '{}'.", dependency.to_string()));
                    }
                }
                // The catalogue carries source files only. Side files must also have been explicitly supplied.
                for (const auto &side : database.side_files_of(id)) {
                    const std::string_view full(side);
                    if (!full.starts_with("assets://") || !files.contains("assets/" + side.substr(9))) {
                        return io_error(std::format("Missing starter side file '{}'.", side));
                    }
                }
                const auto file = database.file_path_of(id);
                if (!file) {
                    return io_error("Cannot locate a starter material dependency.");
                }
                if (files.contains(*file)) {
                    continue;
                }
                const auto source = std::ranges::find_if(available.entries, [&](const item &entry) {
                    return entry.pack == "Pictures" && entry.problem.empty() && entry.files.contains(*file);
                });
                if (source == available.entries.end()) {
                    return io_error(std::format("Missing starter picture '{}'.", *file));
                }
                files.insert(source->files.begin(), source->files.end());
            }
#else
            (void) context;
            (void) available;
            (void) files;
#endif
            return core::status::success();
        }
    }

    const item *catalogue::find(std::string_view id) const {
        const auto found = std::ranges::find(entries, id, &item::id);
        return found == entries.end() ? nullptr : &*found;
    }

    sources catalogue::required_by(std::string_view project, const choices &picked) const {
        sources owners = {};
        choices pending = picked;
        if (!project.empty()) {
            pending.emplace(project);
        }
        while (!pending.empty()) {
            const item *entry = find(*pending.begin());
            pending.erase(pending.begin());
            if (entry == nullptr || !entry->problem.empty()) {
                continue;
            }
            for (const auto &id : entry->needs) {
                if (owners.emplace(id, entry->name).second) {
                    pending.insert(id);
                }
            }
        }
        return owners;
    }

    core::result<catalogue> read(const std::filesystem::path &folder) {
        CONJURE_TRY_ASSIGN(const auto bytes, installed(folder, "catalogue.json"));
        CONJURE_TRY_ASSIGN(const auto doc, core::json::document::parse(bytes));
        catalogue all = {};
        const auto packs = doc.root()["packs"];
        if (doc.root()["schema"].as_i64() != 1 || !packs.is_array() || packs.size() > 32) {
            return io_error("Invalid starter catalogue. Reinstall the editor.");
        }
        choices names = {};
        for (const auto pack : packs) {
            const auto label = pack["name"].as_string();
            if (label.empty() || !names.emplace(label).second) {
                return io_error("Invalid starter pack name.");
            }
            CONJURE_TRY(read_entries(folder, pack["items"], label, all));
        }
        CONJURE_TRY(read_entries(folder, doc.root()["templates"], {}, all));
        choices visiting = {};
        for (auto &entry : all.entries) {
            check_needs(all, entry, visiting);
        }
        return all;
    }

    core::result<sources> prepare(
      editor_context &context,
      const catalogue &available,
      std::string_view project,
      const choices &picked
    ) {
        choices requested = picked;
        if (!project.empty() && !requested.emplace(project).second) {
            return invalid_args("Choose the game in template, not in starter.");
        }
        for (const auto &[name, owner] : available.required_by(project, picked)) {
            requested.insert(name);
        }
        sources files = {};
        for (const auto &name : requested) {
            const item *entry = available.find(name);
            if (entry == nullptr || entry->pack.empty() != (project == name)) {
                return invalid_args(std::format("Unknown starter item '{}'.", name));
            }
            if (!entry->problem.empty()) {
                return invalid_args(std::format("{}: {}", entry->name, entry->problem));
            }
            for (const auto &[path, bytes] : entry->files) {
                const auto [previous, added] = files.emplace(path, bytes);
                if (!added && previous->second != bytes) {
                    return io_error(std::format("Two different starter files need '{}'.", path));
                }
            }
        }
        if (project == "first-person") {
            CONJURE_TRY_ASSIGN(
              const auto cube,
              support::starting_asset(context, "engine://shapes/cube.glb", "conjure.renderer.gltf", "mesh/0")
            );
            const auto scene = files.find("assets/scenes/main.scene.json");
            if (scene == files.end() || scene->second.find(cube.to_string()) == std::string::npos) {
                return io_error("First Person needs the cube that comes with this editor.");
            }
        }
        CONJURE_TRY(include_textures(context, available, files));
        return files;
    }

    core::result<void> check_target(const std::filesystem::path &root, const sources &files) {
        sources names = {};
        choices ids = {};
        for (const auto &[path, bytes] : files) {
            std::string prefix = {};
            for (const auto part : core::str::split(path, '/')) {
                prefix = prefix.empty() ? std::string(part) : std::format("{}/{}", prefix, part);
                const auto [other, added] = names.emplace(core::str::to_lower(prefix), prefix);
                if (!added && other->second != prefix) {
                    return invalid_args(std::format("Two starter paths differ only by case at '{}'.", prefix));
                }
            }
            if (path.ends_with(".meta")) {
                CONJURE_TRY_ASSIGN(const auto meta, assets::parse_asset_meta(bytes));
                if (!ids.insert(meta.id.to_string()).second || !meta.subAssets.empty()) {
                    return invalid_args(std::format("Conflicting starter asset ID at '{}'.", path));
                }
            }
        }
        const auto folder = vfs::native_kind_of(root);
        if (!folder.has_value() && folder.get_error().generic_code() == core::error_code::NOT_FOUND) {
            return core::status::success();
        }

        // Commands can target an existing directory. Never give an unrelated asset a second claim to an ID,
        // or follow a redirected parent even to inspect a sidecar. New Project normally has no files to scan.
        std::vector<std::filesystem::path> pending = {root};
        while (!pending.empty()) {
            const auto current = pending.back();
            pending.pop_back();
            CONJURE_TRY_ASSIGN(const auto children, vfs::list_native_directory(current));
            for (const auto &child : children) {
                const auto path = shown_path(child.path.lexically_relative(root));
                const auto lower = core::str::to_lower(path);
                if (current == root && lower != "assets") {
                    continue;
                }
                const auto match = names.find(lower);
                if (match != names.end() &&
                    (match->second != path || files.contains(path) || child.kind != kind::DIRECTORY)) {
                    return invalid_args(std::format("Starter path '{}' is already taken.", path));
                }
                if (child.kind == kind::DIRECTORY) {
                    pending.push_back(child.path);
                    continue;
                }
                if (child.kind != kind::REGULAR_FILE) {
                    return invalid_args(std::format("Cannot check redirected asset path '{}'.", path));
                }
                if (!lower.ends_with(".meta")) {
                    continue;
                }
                CONJURE_TRY_ASSIGN(const auto text, support::read_file_if_there(child.path));
                const auto existing = assets::parse_asset_meta(text.value_or(""));
                if (!existing.has_value() || ids.contains(existing.value().id.to_string()) ||
                    std::ranges::any_of(existing.value().subAssets, [&](const auto &part) {
                        return ids.contains(part.id.to_string());
                    })) {
                    return invalid_args(std::format("Cannot use starter IDs alongside '{}'.", path));
                }
            }
        }
        return core::status::success();
    }
}
