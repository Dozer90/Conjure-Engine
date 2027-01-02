#include "editor/core/commands/asset_move.h"

#include "editor/core/commands/command_support.h"
#include "editor/core/scene_autosave.h"
#include "editor/core/undo_payload_store.h"
#include "conjure/editor/background_imports.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/undo_stack.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_importer.h"
#include "conjure/core/hash.h"
#include "conjure/core/json/document.h"
#include "conjure/core/native_path.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/core/vfs/path_utils.h"
#include "conjure/engine/project.h"
#include "conjure/engine/project_scripts.h"

#include <algorithm>
#include <format>
#include <functional>
#include <optional>
#include <system_error>

namespace conjure::editor::moving {

    namespace {

        namespace vfs = core::vfs;
        namespace paths = vfs::path_utils;
        using kind = vfs::native_entry_kind;
        using support::invalid_args;

        [[nodiscard]] bool beneath(std::string_view name, std::string_view folder) {
            return name.size() > folder.size() && name[folder.size()] == '/' && name.starts_with(folder);
        }

        [[nodiscard]] core::error outside(std::string_view name) {
            return core::make_error(
              protocol_error_code::STALE_STATE,
              std::format("{} changed outside Conjure. Check Assets and try again.", paths::filename(name))
            );
        }

        [[nodiscard]] core::result<void> checked_name(std::string_view name) {
            if (!valid_name(name)) {
                const auto part = paths::filename(name);
                const auto device = core::str::to_upper(part.substr(0, part.find('.')));
                if (device == "CON" || device == "PRN" || device == "AUX" || device == "NUL" ||
                    (device.size() == 4 && (device.starts_with("COM") || device.starts_with("LPT")))) {
                    return invalid_args(std::format("{} is a reserved name.", device));
                }
                return invalid_args(std::format("Choose a portable name without #, /, or \\. '{}' isn't one.", name));
            }
            return core::status::success();
        }

        [[nodiscard]] core::result<bool> free_destination(
          const location &root,
          const std::string &from,
          const std::string &to
        ) {
            const auto present = vfs::native_kind_of(root.assets / native(to));
            if (present.has_value()) {
                // Two hard links can also be equivalent. The new spelling must not have
                // its own directory entry, even on a case-sensitive Windows volume.
                if (paths::parent(from) == paths::parent(to)) {
                    const auto file = root.assets / native(to);
                    std::error_code error = {};
                    if (std::filesystem::equivalent(core::native_path(file),
                          core::native_path(root.assets / native(from)), error) && !error) {
                        CONJURE_TRY_ASSIGN(const auto entries, vfs::list_native_directory(file.parent_path()));
                        if (std::ranges::none_of(entries, [&](const auto &entry) {
                            return entry.path.filename() == file.filename();
                        })) {
                            return true;
                        }
                    }
                }
                const auto parent = paths::filename(paths::parent(to));
                return invalid_args(std::format(
                  "{} already exists in {}.", paths::filename(to), parent.empty() ? "Assets" : parent
                ));
            }
            if (present.get_error().generic_code() != core::error_code::NOT_FOUND) {
                return present.get_error();
            }
            CONJURE_TRY(vfs::move_native_entry_below(root.assets, native(from), native(to), vfs::native_move::CHECK));
            return false;
        }

        [[nodiscard]] core::result<void> writable(const vfs::native_file_system &files, const std::string &name) {
            if (is_read_only_file(files, name)) {
                return invalid_args(std::format("{} is read-only.", paths::filename(name)));
            }
            return core::status::success();
        }

        [[nodiscard]] core::result<void> record_transfer(
          changes &plan,
          const std::string &from,
          const std::string &to,
          bool folder
        ) {
            CONJURE_TRY_ASSIGN(const bool casing, free_destination(plan.root, from, to));
            transfer item = {.from = from, .to = to, .folder = folder};
            if (casing) {
                item.temporary = paths::join(paths::parent(from), core::uuid::generate().to_string());
                CONJURE_TRY(vfs::move_native_entry_below(
                  plan.root.assets, native(from), native(item.temporary), vfs::native_move::CHECK
                ));
            }
            CONJURE_TRY_ASSIGN(item.identity, identity(plan.root.assets / native(from), folder));
            plan.entries.push_back(std::move(item));
            return core::status::success();
        }

        [[nodiscard]] core::result<void> collect(
          changes &plan,
          const std::string &from,
          const std::string &to,
          usize index,
          bool folder
        ) {
            const auto &root = plan.root;
            const vfs::native_file_system files(root.assets);
            const auto key = std::format("{}/", index);
            std::vector<std::string> pending = {from};
            CONJURE_TRY(record_transfer(plan, from, to, folder));
            if (!folder) {
                const auto meta = from + ".meta";
                CONJURE_TRY(record_transfer(plan, meta, to + ".meta", false));
                // Report a name collision on the visible source first, but transfer its sidecar first.
                std::iter_swap(plan.entries.end() - 1, plan.entries.end() - 2);
                pending.push_back(meta);
            }
            while (!pending.empty()) {
                const auto name = std::move(pending.back());
                pending.pop_back();
                const auto suffix = name.substr(from.size());
                const auto after = to + suffix;
                CONJURE_TRY(checked_name(name));
                CONJURE_TRY(checked_name(after));
                const auto relative = native(name);
                const auto file = root.assets / relative;
                CONJURE_TRY_ASSIGN(const auto type, vfs::native_kind_of(file));
                if (type != kind::DIRECTORY && type != kind::REGULAR_FILE) {
                    return invalid_args(std::format("Cannot move the link or special file '{}'.", name));
                }
                const bool directory = type == kind::DIRECTORY;
                if (!directory) {
                    CONJURE_TRY(writable(files, name));
                }
                CONJURE_TRY_ASSIGN(const auto stamp, identity(file, directory));
                if (!plan.names.try_emplace(name, after).second) {
                    return invalid_args(std::format("'{}' was selected twice.", name));
                }
                if (!directory && !core::str::iends_with(name, ".meta")) {
                    plan.paths.emplace_back(name, after);
                    auto [entry, unique] = plan.foldedFiles.try_emplace(core::str::fold_case_unicode(name), after);
                    if (!unique) {
                        entry->second.clear();   // ambiguous, only the exact spelling can win
                    }
                    if (paths::has_extension(name, ".cs")) {
                        CONJURE_TRY_ASSIGN(
                          const auto assets, engine::script_assets_folder(root.project, root.assets)
                        );
                        if (auto why = engine::script_path_problem(after, assets); !why.empty()) {
                            return invalid_args(std::move(why));
                        }
                    }
                }
                if (directory) {
                    // Check intermediate mount boundaries too, just as for Delete Folder.
                    const auto beside = relative.parent_path() / core::uuid::generate().to_string();
                    CONJURE_TRY(vfs::move_native_entry_below(root.assets, relative, beside, vfs::native_move::CHECK));
                    CONJURE_TRY_ASSIGN(const auto children, vfs::list_native_directory(file));
                    for (const auto &child : children) {
                        pending.push_back(name + "/" + text(child.path.filename()));
                    }
                }
                // These names are relative to the corresponding top-level item in either direction.
                const auto part = key + suffix;
                plan.facts.push_back(part + (directory ? ":directory" : ":file"));
                plan.stamps.push_back(part + ":" + stamp);
            }
            return core::status::success();
        }

        [[nodiscard]] core::result<void> replay_documents(changes &plan, const history &previous, bool undo);

        [[nodiscard]] core::result<void> check_records(
          editor_context &context,
          changes &plan,
          const std::vector<transfer> &roots,
          const history *previous,
          bool undo
        ) {
            const auto &database = *context.asset_database();
            const auto pending = ", " + context.pending_import_files() + ", ";
            const vfs::native_file_system files(plan.root.assets);
            core::flat_hash_set<std::string> protectedNames = {};
            for (const auto &row : roots) {
                protectedNames.insert(row.from);
                protectedNames.insert(row.to);
            }
            core::flat_hash_set<std::string> primaries = {};
            for (const auto &record : database.records()) {
                if (record.is_sub_asset() || database.mounts()[record.mountIndex].name != "assets") {
                    continue;
                }
                const auto &name = record.relativePath;
                const auto placed = plan.names.find(name);
                if (placed == plan.names.end()) {
                    // A case-sensitive volume can hold both spellings. Never redirect a
                    // reference to a different, unselected source sharing the folded key.
                    if (record.status != assets::asset_record_status::MISSING_SOURCE) {
                        plan.foldedFiles.erase(core::str::fold_case_unicode(name));
                    }
                    for (std::string_view path = name; !path.empty(); path = paths::parent(path)) {
                        if (protectedNames.contains(std::string(path))) {
                            return outside(name);
                        }
                    }
                    continue;
                }
                if (record.status == assets::asset_record_status::MISSING_SOURCE ||
                    record.status == assets::asset_record_status::META_INVALID ||
                    record.status == assets::asset_record_status::DUPLICATE_UUID ||
                    !plan.names.contains(name + ".meta") || !primaries.insert(name).second) {
                    return invalid_args(std::format("Repair {} and its .meta before moving it.", name));
                }
                if (context.has_scene() && core::str::iends_with(name, ".scene.json") &&
                    context.is_open_scene(record.id)) {
                    if (previous == nullptr && context.scene_dirty()) {
                        return invalid_args(std::format("Save {} before moving it.", stem(database, name)));
                    }
                    plan.scene = "assets://" + placed->second;
                }
                plan.facts.push_back(record.id.to_string() + ":" + std::min(name, placed->second));
            }
            for (const auto &path : plan.paths) {
                const auto &name = path.first;
                if (plan.names.contains(name + ".meta") && !primaries.contains(name)) {
                    return invalid_args(std::format("Import or repair {} before moving it.", name));
                }
            }
            for (const auto &path : plan.names) {
                const auto &name = path.first;
                if (name.ends_with(".meta") && !primaries.contains(name.substr(0, name.size() - 5))) {
                    return invalid_args(std::format("Repair {} before moving it.", name));
                }
            }
            CONJURE_TRY(gather_references(context, plan));
            // Only documents this step can still edit need write access or a Properties check.
            if (previous != nullptr) {
                CONJURE_TRY(replay_documents(plan, *previous, undo));
            }
            const auto check = [&](const std::string &name) -> core::result<void> {
                const auto path = "assets://" + name;
                if (pending.find(", " + path + ", ") != std::string::npos ||
                    pending.find(", " + path + "/") != std::string::npos) {
                    return invalid_args(std::format("Apply or Revert changes to {} in Properties first.", name));
                }
                return core::status::success();
            };
            for (const auto &row : roots) {
                CONJURE_TRY(check(row.from));
            }
            for (const auto &edit : plan.documents) {
                if (!edit.name.empty()) {
                    CONJURE_TRY(check(edit.name));
                    CONJURE_TRY(writable(files, edit.name));
                    CONJURE_TRY(support::require_writable(context, "assets://" + edit.name));
                }
            }
            return core::status::success();
        }

        [[nodiscard]] core::result<std::vector<transfer>> selection(
          editor_context &context,
          const location &root,
          const core::json::value &moves
        ) {
            auto &database = *context.asset_database();
            std::vector<transfer> roots = {};
            core::flat_hash_set<std::string> selected = {};
            core::flat_hash_set<std::string> targets = {};
            core::flat_hash_set<std::string> listed = {};
            core::flat_hash_map<std::string, kind> spellings = {};
            if (!moves.is_array()) {
                return invalid_args("Select assets or folders to move.");
            }
            for (const auto row : moves) {
                const auto from = row["from"].as_string();
                if (!from.starts_with("assets://")) {
                    return invalid_args("Choose files or folders under Assets.");
                }
                selected.insert(std::string(from.substr(9)));
            }
            for (const auto row : moves) {
                const std::string from(row["from"].as_string().substr(9));
                const auto path = row["to"].as_string();
                if (!path.starts_with("assets://") || from.empty()) {
                    return invalid_args("Choose a destination under Assets.");
                }
                const std::string to(path.substr(9));
                CONJURE_TRY(checked_name(from));
                CONJURE_TRY(checked_name(to));
                auto parent = paths::parent(from);
                while (!parent.empty() && !selected.contains(std::string(parent))) {
                    parent = paths::parent(parent);
                }
                if (!parent.empty()) {
                    continue;
                }
                if (from == to) {
                    return invalid_args(std::format("{} is already there.", paths::filename(from)));
                }
                if (!targets.insert(core::str::to_lower(to)).second) {
                    return invalid_args(std::format("Choose different names for both {} files.", paths::filename(to)));
                }
                CONJURE_TRY(support::require_writable(context, "assets://" + from));
                CONJURE_TRY(support::require_writable(context, "assets://" + to));
                if (const auto why = support::folder_delete_restriction(context, from); !why.empty()) {
                    return invalid_args(why);
                }
                // Reject short names and alternate spelling below the mount. A folder alias
                // could otherwise leave a whole family behind under a different spelling.
                for (const auto &name : {native(from), native(to).parent_path()}) {
                    auto parentPath = root.assets;
                    for (const auto &component : name) {
                        if (listed.insert(text(parentPath)).second) {
                            CONJURE_TRY_ASSIGN(const auto entries, vfs::list_native_directory(parentPath));
                            for (const auto &entry : entries) {
                                spellings.try_emplace(text(entry.path), entry.kind);
                            }
                        }
                        parentPath /= component;
                        const auto match = spellings.find(text(parentPath));
                        if (match == spellings.end() || match->second == kind::LINK) {
                            return outside(text(name));
                        }
                    }
                }
                const auto source = root.assets / native(from);
                CONJURE_TRY_ASSIGN(const auto type, vfs::native_kind_of(source));
                const bool folder = type == kind::DIRECTORY;
                if (folder && beneath(core::str::to_lower(to), core::str::to_lower(from))) {
                    return invalid_args(std::format("You can't move {} inside itself.", paths::filename(from)));
                }
                if (!folder) {
                    if (!database.find_by_path("assets://" + from).has_value() ||
                        paths::filename(from).substr(stem(database, from).size()) !=
                          paths::filename(to).substr(stem(database, to).size())) {
                        return invalid_args("Choose an asset and keep its file extension.");
                    }
                }
                if (const auto expected = row["identity"].as_string(); !expected.empty()) {
                    CONJURE_TRY_ASSIGN(const auto id, identity(source, folder));
                    if (id != expected) {
                        return outside(from);
                    }
                }
                roots.push_back({.from = from, .to = to, .folder = folder});
            }
            if (roots.empty()) {
                return invalid_args("Select assets or folders to move.");
            }
            for (const auto &row : roots) {
                for (std::string_view path = row.to; !path.empty(); path = paths::parent(path)) {
                    if (selected.contains(std::string(path))) {
                        return invalid_args("Choose a destination outside the selection.");
                    }
                }
            }
            return roots;
        }

        // The importer finds a font's glyph list by the font's own name, so the list goes along under the new one.
        // Both are in the history step, whose Undo then names the list itself.
        [[nodiscard]] core::result<void> add_glyph_lists(
          editor_context &context,
          const location &root,
          std::vector<transfer> &roots,
          bool replays
        ) {
            const auto chosen = roots.size();
            for (usize index = 0; index < chosen; ++index) {
                if (roots[index].folder) {
                    continue;
                }
                CONJURE_TRY_ASSIGN(const auto list, glyph_list_beside(root.assets, roots[index].from));
                if (list.empty() || std::ranges::find(roots, list, &transfer::from) != roots.end()) {
                    continue;
                }
                const auto to = glyph_list_of(roots[index].to);
                bool stays = list == to;    // only the font's own letter case changes, to the one its list has already
                if (replays && !stays) {
                    // A step that renamed the list names it. One that the font finds by either name keeps its own.
                    CONJURE_TRY_ASSIGN(const auto found, glyph_list_beside(root.assets, roots[index].to));
                    stays = found == list;
                }
                if (stays) {
                    continue;
                }
                if (std::ranges::find(roots, to, &transfer::to) != roots.end()) {
                    return invalid_args(std::format("Choose different names for both {} files.", paths::filename(to)));
                }
                if (!context.asset_database()->find_by_path("assets://" + list).has_value()) {
                    return invalid_args(std::format(
                      "Import or repair {} before moving {}.", list, paths::filename(roots[index].from)
                    ));
                }
                CONJURE_TRY(support::require_writable(context, "assets://" + list));
                CONJURE_TRY(support::require_writable(context, "assets://" + to));
                roots.push_back({.from = list, .to = to});
            }
            return core::status::success();
        }

        [[nodiscard]] std::string digest(std::vector<std::string> &facts) {
            std::ranges::sort(facts);
            u64 hash = core::hash::FNV1A64_OFFSET_BASIS;
            for (const auto &fact : facts) {
                hash = core::hash::fnv1a64(fact, hash);
                hash = core::hash::fnv1a64("\n", hash);
            }
            return std::format("{:016x}", hash);
        }

        // Reverse the exact document edits in this history entry. New uses or outside edits
        // require a fresh move. Do not rewrite them on the strength of an earlier answer.
        // Scripts are edited outside Conjure all the time: one this entry updated follows the move with
        // whatever else it says by now, and one it never touched stays as it is.
        [[nodiscard]] core::result<void> replay_documents(changes &plan, const history &previous, bool undo) {
            const auto is_script = [](const replacement &edit) {
                return core::str::iends_with(edit.name, ".cs");
            };
            const auto recorded = [&](const replacement &edit) {
                const auto key = undo ? destination(plan, edit.name) : edit.name;
                return std::ranges::find(previous.edits, key, &replacement::name);
            };
            std::erase_if(plan.documents, [&](const replacement &edit) {
                if (!is_script(edit)) {
                    return false;
                }
                const auto old = recorded(edit);
                return old == previous.edits.end() || old->scriptId != edit.scriptId;
            });
            if (std::ranges::count_if(previous.edits, std::not_fn(is_script)) !=
                std::ranges::count_if(plan.documents, std::not_fn(is_script))) {
                return invalid_args("References changed outside Conjure. Check Assets and try again.");
            }
            for (auto &edit : plan.documents) {
                const auto old = recorded(edit);
                if (old != previous.edits.end() && edit.before == (undo ? old->after : old->before)) {
                    edit.after = undo ? old->before : old->after;
                } else if (!is_script(edit)) {
                    return outside(edit.name.empty() ? plan.root.projectFile : edit.name);
                }
            }
            return core::status::success();
        }

    }   // namespace

    usize history::memory() const noexcept {
        usize total = sizeof(history) + edits.capacity() * sizeof(replacement);
        total += layout.capacity() * sizeof(std::string);
        for (const auto &fact : layout) {
            total += fact.size();
        }
        for (const auto &edit : edits) {
            total += edit.name.size() + edit.before.size() + edit.after.size();
        }
        return total;
    }

    std::string stem(const assets::asset_database &database, std::string_view name) {
        const auto file = paths::filename(name);
        auto result = paths::stem(file);
        for (const auto suffix : {".scene.json", ".prefab.json", ".ui.json", ".uiregistry.json", ".font.json",
                 ".glyphs.json", ".contracts.json"}) {
            if (file.size() > std::string_view(suffix).size() && core::str::iends_with(file, suffix)) {
                result = file.substr(0, file.size() - std::string_view(suffix).size());
            }
        }
        if (const auto *importer = database.importers().find_for_path(file)) {
            for (auto suffix : importer->extensions()) {
                if (suffix.starts_with('.')) {
                    suffix.remove_prefix(1);
                }
                if (file.size() > suffix.size() + 1 && file.size() - suffix.size() - 1 < result.size() &&
                    file[file.size() - suffix.size() - 1] == '.' && core::str::iends_with(file, suffix)) {
                    result = file.substr(0, file.size() - suffix.size() - 1);
                }
            }
        }
        return std::string(result);
    }

    core::result<void> prepare_resolution(
      editor_context &context, changes &plan, const core::json::value &moves
    ) {
        plan.updateScripts = true;
        CONJURE_TRY_ASSIGN(const auto roots, selection(context, plan.root, moves));
        for (usize index = 0; index < roots.size(); ++index) {
            const auto &row = roots[index];
            CONJURE_TRY(collect(plan, row.from, row.to, index, row.folder));
        }
        CONJURE_TRY(check_records(context, plan, roots, nullptr, false));
        if (plan.warnings.size() != plan.scriptPaths) {
            return invalid_args("Conjure cannot update every script path safely. Keep this file.");
        }
        return core::status::success();
    }

    core::result<command_outcome> move_assets(command_invocation &invocation, const history *previous) {
        auto &context = invocation.context;
        support::tell_history(invocation, true);
        if (!context.play().is_editing()) {
            return invalid_args("Stop Play before moving assets.");
        }
        auto *database = context.asset_database();
        auto *project = context.project();
        if (database == nullptr || project == nullptr || database->vfs().is_read_only() ||
            dynamic_cast<vfs::native_file_system *>(&database->vfs()) == nullptr) {
            return invalid_args("Open a writable project before moving assets.");
        }
        if (context.imports().running() || database->has_open_batch() || database->deferred_imports().remaining != 0) {
            return core::make_error(protocol_error_code::BUSY, "Wait for asset imports to finish.");
        }
        if (invocation.takingBack && previous == nullptr) {
            return invalid_args("This asset move has no Undo record.");
        }
        changes plan = {};
        plan.root = {project->root_directory(), project->assets_directory(), project->file_name()};
        plan.updateScripts = invocation.args["updateScripts"].as_bool();
        CONJURE_TRY_ASSIGN(auto roots, selection(context, plan.root, invocation.args["moves"]));
        const auto chosen = roots.size();
        CONJURE_TRY(add_glyph_lists(context, plan.root, roots, previous != nullptr));
        auto forward = core::json::document::array();
        auto backward = core::json::document::array();
        for (usize index = 0; index < roots.size(); ++index) {
            const auto &row = roots[index];
            CONJURE_TRY(collect(plan, row.from, row.to, index, row.folder));
            const auto from = "assets://" + row.from;
            const auto to = "assets://" + row.to;
            forward.push_back(core::json::object({{"from", from}, {"to", to}}));
            backward.push_back(core::json::object({{"from", to}, {"to", from}}));
        }
        CONJURE_TRY(check_records(context, plan, roots, previous, invocation.files.undo));
        std::optional<engine::project> edited = {};
        std::vector<std::string> rewritten = {};
        for (const auto &edit : plan.documents) {
            if (edit.name.empty()) {
                CONJURE_TRY_ASSIGN(edited, project->reparse(edit.after));
            } else {
                rewritten.push_back(edit.name);
            }
        }
        // Save As can add a new scene and its sidecar inside a renamed folder without creating an Undo step.
        // Carry those entries with the folder, but require every original name, kind, and ID in either direction.
        std::ranges::sort(plan.facts);
        if (previous != nullptr && !std::ranges::includes(plan.facts, previous->layout)) {
            return outside(roots.front().from);
        }
        // Confirmation still covers the entire current selection, stamps, warnings, and document contents.
        plan.stamps.insert(plan.stamps.end(), plan.facts.begin(), plan.facts.end());
        auto warnings = core::json::document::array();
        for (const auto &message : plan.warnings) {
            warnings.push_back(message);
            plan.stamps.push_back(message);
        }
        auto uses = core::json::document::array();
        for (const auto &use : plan.uses) {
            uses.push_back(core::json::object({
              {"file", use.file}, {"line", static_cast<u64>(use.line)}, {"path", use.path}, {"rewrites", use.rewrites}
            }));
        }
        // The answer to the preview decides whether the scripts change, so both answers have the same token.
        for (const auto *edits : {&plan.documents, &plan.scripts}) {
            for (const auto &edit : *edits) {
                plan.stamps.push_back(edit.name + ":" + std::to_string(core::hash::fnv1a64(edit.before)));
                if (!edit.scriptId.is_null()) {
                    plan.stamps.push_back(edit.name + ":" + edit.scriptId.to_string());
                }
            }
        }
        plan.stamps.push_back(forward.to_string());
        const auto token = digest(plan.stamps);
        const auto expected = invocation.args["expected"].as_string();
        if ((!expected.empty() && expected != token) ||
            (!previous && !plan.warnings.empty() && expected.empty() && !invocation.args["dryRun"].as_bool())) {
            return outside(roots.front().from);
        }

        command_outcome outcome = {};
        const bool dry = invocation.args["dryRun"].as_bool();
        outcome.label = chosen > 1 ? std::format("Move {} items", chosen) :
          std::format("{} '{}'", paths::parent(roots.front().from) == paths::parent(roots.front().to) ?
            "Rename" : "Move", paths::filename(roots.front().from));
        outcome.result = core::json::object({
            {"moves", forward}, {"dryRun", dry}, {"expected", token}, {"scripts", warnings},
            {"scriptPaths", static_cast<u64>(plan.scriptPaths)}, {"uses", uses},
            {"documents", static_cast<u64>(plan.documents.size())}, {"files", static_cast<u64>(plan.paths.size())}
        });
        outcome.skipRecording = dry || invocation.takingBack;
        if (!previous) {
            const auto step = [&](const core::json::document &moves) {
                auto args = core::json::object({{"moves", moves}});
                if (plan.updateScripts) {
                    args.set("updateScripts", true);
                }
                return args;
            };
            outcome.inverse = command_inverse{"asset.move", step(backward)};
            outcome.replay = command_request{"asset.move", step(forward)};
            auto saved = std::make_shared<history>();
            saved->layout = std::move(plan.facts);
            saved->edits = plan.documents;
            keep_move(*outcome.inverse, std::move(saved));
            if (!context.undo().fits(undo_stack::size_of(outcome.label, *outcome.replay, *outcome.inverse))) {
                return invalid_args("This move exceeds the Undo limit. Move fewer items at once.");
            }
        }
        if (dry) {
            outcome.inverse.reset();
            outcome.replay.reset();
            return outcome;
        }
        const auto moved = database->relocate_sources(plan.paths, rewritten, [&]() {
            return apply(context.undo_payloads(), plan.root, plan.entries, plan.documents);
        });
        if (!moved.has_value()) {
            return support::io_error(std::string(moved.get_error().message()));
        }
        if (edited.has_value()) {
            *project = std::move(*edited);
        }
        if (!plan.scene.empty()) {
            const bool dirty = context.scene_dirty();
            context.set_scene_path(plan.scene);
            scene_autosave::set_loaded_path(context, plan.scene);
            if (dirty) {
                context.set_scene_dirty(true);
            }
            // Undo and Redo can get here with a copy on disk. It still names the file as it was called before, and
            // after a crash it would not find it. A scene without unsaved changes needs none.
            if (auto *autosave = scene_autosave::get(context); autosave != nullptr) {
                autosave->tick(context, true);
            }
        }
        context.note_asset_folders_changed();
        editor_context::asset_folder_moves folders = {};
        for (const auto &row : roots) {
            if (row.folder) {
                folders.emplace(row.from, row.to);
            }
        }
        if (!folders.empty()) {
            context.on_asset_folders_moved().emit(folders);
        }
        return outcome;
    }

}   // namespace conjure::editor::moving
