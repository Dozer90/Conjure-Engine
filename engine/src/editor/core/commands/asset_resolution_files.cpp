#include "editor/core/commands/asset_resolution.h"

#include "editor/core/commands/asset_duplicate.h"
#include "editor/core/commands/command_support.h"
#include "editor/core/undo_payload_store.h"
#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/editor_context.h"

#include "conjure/core/hash.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/engine/project.h"

#include <algorithm>
#include <charconv>
#include <format>
#include <optional>
#include <utility>

namespace conjure::editor::resolving {

    namespace {

        namespace vfs = core::vfs;
        using moving::native;
        using moving::text;

        [[nodiscard]] core::error changed(std::string_view path) {
            return core::make_error(protocol_error_code::STALE_STATE,
              std::format("The files or references changed at '{}'. Restore them and try again.", path));
        }

        // A kept file keeps its ancestors. Moved files leave first, so otherwise empty
        // directories can be parked whole, with no regeneration of their contents on Undo.
        [[nodiscard]] core::result<void> select_roots(
          history &saved, const std::set<std::string> &keep, const std::string &name
        ) {
            if (!moving::valid_name(name)) {
                return changed(name);
            }
            if (keep.contains(name) || std::ranges::any_of(saved.transfers, [&](const auto &item) {
                return item.first == name;
            })) {
                return core::status::success();
            }
            const auto path = saved.root.assets / native(name);
            CONJURE_TRY_ASSIGN(const auto kind, vfs::native_kind_of(path));
            const bool folder = kind == vfs::native_entry_kind::DIRECTORY;
            if (!folder && kind != vfs::native_entry_kind::REGULAR_FILE) {
                return changed(name);
            }
            const auto prefix = name + "/";
            const auto at = keep.lower_bound(prefix);
            if (folder && at != keep.end() && at->starts_with(prefix)) {
                CONJURE_TRY_ASSIGN(const auto contents, vfs::list_native_directory(path));
                for (const auto &child : contents) {
                    CONJURE_TRY(select_roots(saved, keep, prefix + text(child.path.filename())));
                }
            } else {
                saved.parked.push_back({name, folder});
            }
            return core::status::success();
        }

        [[nodiscard]] core::result<void> route(const history &saved, const std::string &name) {
            const auto path = (saved.root.assets / native(name)).lexically_relative(saved.root.project);
            return vfs::move_native_entry_below(saved.root.project, path,
              path.parent_path() / core::uuid::generate().to_string(), vfs::native_move::CHECK);
        }

        [[nodiscard]] core::result<duplicating::inventory> contents(
          const history &saved, const std::filesystem::path &stage, bool undo
        ) {
            duplicating::inventory files = {};
            for (usize index = 0; index < saved.parked.size(); ++index) {
                const auto &name = saved.parked[index].name;
                if (!undo) {
                    CONJURE_TRY(route(saved, name));
                }
                const auto path = undo ? stage / std::to_string(index) : saved.root.assets / native(name);
                CONJURE_TRY(duplicating::inspect_contents(files, path, name));
            }
            for (const auto &[from, to] : saved.transfers) {
                const auto &live = undo ? to : from;
                CONJURE_TRY(route(saved, live));
                CONJURE_TRY(duplicating::inspect_contents(files, saved.root.assets / native(live), from));
                // A moved owner is checked byte for byte in the journal, against its current side.
                if (std::ranges::find(saved.documents, from, &moving::replacement::name) != saved.documents.end()) {
                    files[from] = "edited";
                }
            }
            return files;
        }

        [[nodiscard]] u64 references(const inventory &items, std::string_view closed) {
            std::vector<std::string> facts = {};
            for (const auto &[key, entry] : items) {
                facts.push_back(key + ":" + entry.path);
                for (const auto &use : entry.sites) {
                    if (use.owner != closed) {
                        facts.push_back(std::format("{} {} {} {} {} {}", key, use.owner,
                          use.entity, use.component, use.pointer, use.reason));
                    }
                }
            }
            std::ranges::sort(facts);
            auto digest = core::hash::FNV1A64_OFFSET_BASIS;
            for (const auto &fact : facts) {
                digest = core::hash::fnv1a64(std::format("{}:{}", fact.size(), fact), digest);
            }
            return digest;
        }

        [[nodiscard]] core::result<void> index(
          assets::asset_database &database, const assets::asset_database::folder_records &records, bool restore
        ) {
            return database.move_folder(records, restore, [] { return core::status::success(); });
        }

        [[nodiscard]] core::result<void> run_batch(
          command_invocation &invocation, const history &saved, const std::filesystem::path &stage,
          bool undo, bool first
        ) {
            auto &context = invocation.context;
            auto &store = context.undo_payloads();
            auto &database = *context.asset_database();
            const auto &root = saved.root;
            const auto paths = [&](const std::string &name) {
                return text((root.assets / native(name)).lexically_relative(root.project));
            };
            std::vector<moving::transfer> entries = {};
            for (const auto &[from, to] : saved.transfers) {
                entries.push_back({paths(from), paths(to)});
            }
            for (usize i = 0; i < saved.parked.size(); ++i) {
                const auto &entry = saved.parked[i];
                const auto path = text((stage / std::to_string(i)).lexically_relative(root.project));
                entries.push_back({paths(entry.name), path, {}, {}, entry.folder});
            }
            auto files = saved.relocations;
            auto documents = saved.documents;
            if (undo) {
                std::ranges::reverse(entries);
                for (auto &entry : entries) {
                    std::swap(entry.from, entry.to);
                }
                for (auto &[from, to] : files) {
                    for (auto &edit : documents) {
                        if (edit.name == from) {
                            edit.name = to;
                        }
                    }
                    std::swap(from, to);
                }
                for (auto &edit : documents) {
                    std::swap(edit.before, edit.after);
                }
            }
            const auto pending = ", " + context.pending_import_files() + ", ";
            const auto check = [&](const std::string &name) -> core::result<void> {
                const auto path = "assets://" + name;
                if (pending.find(", " + path + ", ") != std::string::npos ||
                    pending.find(", " + path + "/") != std::string::npos) {
                    return support::invalid_args(std::format("Apply or revert changes to {} first.", path));
                }
                return support::require_writable(context, path);
            };
            for (const auto &item : saved.parked) {
                CONJURE_TRY(check(item.name));
            }
            for (const auto &[from, to] : files) {
                CONJURE_TRY(check(from));
                CONJURE_TRY(check(to));
            }
            for (auto &entry : entries) {
                const auto from = native(entry.from);
                const auto to = native(entry.to);
                CONJURE_TRY(vfs::move_native_entry_below(root.project, from, to, vfs::native_move::CHECK));
                CONJURE_TRY_ASSIGN(entry.identity, moving::identity(root.project / from, entry.folder));
            }
            // Saving the open scene rewrites its file. Its live components are the current version then: they carry the
            // change, and the next save writes it.
            const auto openScene = std::ranges::find_if(documents, [&](const auto &doc) {
                return !saved.scene.empty() && "assets://" + doc.name == saved.scene;
            });
            bool unsaved = saved.dirty || openScene == documents.end();
            if (!first && openScene != documents.end() && context.scene_path() == saved.scene) {
                CONJURE_TRY_ASSIGN(const auto current, moving::read_document(root, openScene->name));
                if (current != openScene->before) {
                    documents.erase(openScene);
                    unsaved = true;
                }
            }
            std::vector<std::string> rewritten = {};
            std::optional<core::file_lock> lock = {};
            std::optional<engine::project> edited = {};
            for (const auto &doc : documents) {
                if (doc.name.empty()) {
                    CONJURE_TRY_ASSIGN(lock, support::lock_project_settings(root.project));
                    CONJURE_TRY_ASSIGN(edited, context.project()->reparse(doc.after));
                } else {
                    CONJURE_TRY(check(doc.name));
                    rewritten.push_back(doc.name);
                }
                // An ordinary edit between operations should not leave an interrupted journal.
                // The final atomic replacement checks the bytes again.
                CONJURE_TRY_ASSIGN(const auto current, moving::read_document(root, doc.name));
                if (current != doc.before) {
                    return changed(doc.name.empty() ? root.projectFile : doc.name);
                }
            }
            usize completed = 0;
            bool live = false;
            const moving::copy_batch batch = {
                saved.slot->name(),
                [&]() -> core::result<void> {
                    for (const auto &record : saved.records) {
                        CONJURE_TRY(index(database, record, undo));
                        ++completed;
                    }
                    CONJURE_TRY(apply_live(context, saved, undo));
                    live = true;
                    return core::status::success();
                },
                true
            };
            const auto result = database.relocate_sources(files, rewritten, [&] {
                return moving::apply(store, root, entries, documents, &batch);
            });
            if (!result.has_value()) {
                if (moving::pending(stage.parent_path())) {
                    store.set_copy_parked(*saved.slot, 0, false);
                }
                while (completed != 0) {
                    CONJURE_TRY(index(database, saved.records[--completed], !undo));
                }
                if (live) {
                    CONJURE_TRY(apply_live(context, saved, !undo));
                }
                return support::io_error(std::string(result.get_error().message()));
            }
            if (edited) {
                *context.project() = std::move(*edited);
            }
            if (!saved.live.empty()) {
                context.set_scene_dirty(unsaved);
            }
            store.set_copy_parked(*saved.slot, saved.bytes, !undo);
            context.note_asset_folders_changed();
            return core::status::success();
        }

    }   // namespace

    core::result<void> prepare_files(editor_context &context, plan &work, history &saved) {
        auto &database = *context.asset_database();
        saved.targets = std::move(work.targets);
        saved.folder = work.folder;
        saved.relocations = work.moves.paths;
        for (const auto &entry : work.moves.entries) {
            saved.transfers.emplace_back(entry.from, entry.to);
        }
        std::set<std::string> keep = {};
        for (const auto &path : work.retained) {
            if (!work.moves.names.contains(path.substr(9))) {
                keep.insert(path.substr(9));
                keep.insert(path.substr(9) + ".meta");
            }
        }
        for (const auto &[key, item] : work.items) {
            saved.names.insert(item.path);
            if (key != item.path) {
                const auto id = core::uuid::parse(key);
                if (!id) {
                    return changed(item.path);
                }
                saved.ids.push_back(*id);
                if (item.part.empty() && work.removed.contains(item.path)) {
                    if (database.is_shadowed(*id)) {
                        return changed(item.path);
                    }
                    saved.closeScene = saved.closeScene || context.is_open_scene(*id);
                }
            }
        }
        const auto &root = saved.root;
        if (!work.folder.empty()) {
            CONJURE_TRY(select_roots(saved, keep, work.folder.substr(9)));
        }
        for (const auto &path : work.removed) {
            const auto name = path.substr(9);
            const auto id = database.find_by_path(path);
            if (id && !work.items.contains(id->to_string())) {
                return changed(path);
            }
            CONJURE_TRY_ASSIGN(auto record, database.capture_folder(path));
            saved.records.push_back(std::move(record));
            for (const auto &leaf : {name + ".meta", name}) {
                const auto checked = route(saved, leaf);
                if (!checked.has_value()) {
                    if (checked.get_error().generic_code() != core::error_code::NOT_FOUND) {
                        return checked.get_error();
                    }
                    saved.absent.insert(leaf);
                    continue;
                }
                CONJURE_TRY_ASSIGN(const auto kind, vfs::native_kind_of(root.assets / native(leaf)));
                if (kind != vfs::native_entry_kind::REGULAR_FILE) {
                    return changed(leaf);
                } else if (work.folder.empty()) {
                    CONJURE_TRY(select_roots(saved, keep, leaf));
                }
            }
        }
        saved.uses = references(work.items, saved.closeScene ? saved.scene : "");
        CONJURE_TRY_ASSIGN(saved.contents, contents(saved, {}, false));
        for (const auto &[name, stamp] : saved.contents) {
            if (!work.moves.names.contains(name) && stamp != "folder") {
                u64 size = 0;
                const auto length = std::from_chars(stamp.data(), stamp.data() + stamp.size(), size);
                if (length.ec != std::errc{}) {
                    return changed(name);
                }
                saved.bytes += size;
            }
        }
        return core::status::success();
    }

    core::result<void> exchange(command_invocation &invocation, const history &saved, bool undo, bool first) {
        auto &context = invocation.context;
        const auto &root = saved.root;
        if (context.project()->root_directory() != root.project ||
            context.project()->assets_directory() != root.assets ||
            context.project()->file_name() != root.projectFile || saved.slot->stored() != undo) {
            return changed(root.projectFile);
        }
        if (!first && !undo) {
            // A prior close never gives permission to discard a scene opened after Undo.
            for (const auto &id : saved.ids) {
                if (context.is_open_scene(id)) {
                    return changed(context.scene_path());
                }
            }
            for (const auto &target : saved.targets) {
                const auto &database = *context.asset_database();
                const auto record = database.find(target.id);
                if (!record || record->status != assets::asset_record_status::OK ||
                    database.asset_path_of(target.id) != target.path) {
                    return changed(target.path);
                }
                CONJURE_TRY_ASSIGN(const auto stamp, target_stamp(root, target.path));
                if (stamp != target.stamp) {
                    return changed(target.path);
                }
            }
            const auto now = inspect(context, saved.ids, saved.names);
            if (references(now, saved.closeScene ? saved.scene : "") != saved.uses) {
                return changed(saved.folder.empty() ? *saved.names.begin() : saved.folder);
            }
        }
        for (const auto &name : saved.absent) {
            const auto state = route(saved, name);
            if (state.has_value() || state.get_error().generic_code() != core::error_code::NOT_FOUND) {
                return changed(name);
            }
        }
        CONJURE_TRY_ASSIGN(const auto session, context.undo_payloads().move_session());
        const auto stage = session / native(saved.slot->name());
        if (undo) {
            CONJURE_TRY(moving::identity(stage, true));
        }
        CONJURE_TRY_ASSIGN(const auto now, contents(saved, stage, undo));
        if (now != saved.contents) {
            return changed(saved.folder.empty() ? *saved.names.begin() : saved.folder);
        }
        if (!undo) {
            CONJURE_TRY(vfs::create_native_directory(stage));
        }
        const auto applied = run_batch(invocation, saved, stage, undo, first);
        if (undo == applied.has_value()) {
            duplicating::clean_stage(root.project, stage, false);
        }
        return applied;
    }

}   // namespace conjure::editor::resolving
