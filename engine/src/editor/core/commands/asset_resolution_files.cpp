#include "editor/core/commands/asset_resolution.h"

#include "editor/core/commands/asset_duplicate.h"
#include "editor/core/commands/command_support.h"
#include "editor/core/scene_autosave.h"
#include "editor/core/undo_payload_store.h"
#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/editor_context.h"

#include "conjure/core/hash.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/native_path.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/engine/project.h"

#include <algorithm>
#include <charconv>
#include <format>
#include <optional>
#include <system_error>
#include <utility>

namespace conjure::editor::resolving {

    namespace {

        namespace vfs = core::vfs;
        using moving::native;
        using moving::text;

        // The files hold nothing by this name, so it can stand for the open scene beside them.
        constexpr auto OPEN_SCENE = "open scene";

        [[nodiscard]] core::error changed(std::string_view path) {
            return core::make_error(protocol_error_code::STALE_STATE,
              std::format("The files or references changed at '{}'. Restore them and try again.", path));
        }

        // A kept file keeps its ancestors. Moved files leave first, so otherwise empty
        // directories can be parked whole, with no regeneration of their contents on Undo.
        [[nodiscard]] core::result<void> select_roots(
          history &saved, const std::set<std::string> &keep, const std::string &name
        ) {
            if (!moving::valid_loose_name(name)) {
                return support::invalid_args(std::format(
                  "Rename 'assets://{}' first. Only the whole folder can go with a file of that name.", name
                ));
            }
            if (keep.contains(name) || std::ranges::any_of(saved.transfers, [&](const auto &item) {
                return item.first == name;
            })) {
                return core::status::success();
            }
            const auto path = saved.root.assets / native(name);
            CONJURE_TRY_ASSIGN(const auto kind, vfs::native_kind_of(path));
            const bool folder = kind == vfs::native_entry_kind::DIRECTORY;
            if (!folder && kind != vfs::native_entry_kind::REGULAR_FILE && kind != vfs::native_entry_kind::LINK) {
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

        // The files that stay where they are, with their sidecars. Moved ones leave before the rest goes.
        [[nodiscard]] std::set<std::string> staying(const plan &work) {
            std::set<std::string> keep = {};
            for (const auto &path : work.retained) {
                if (!work.moves.names.contains(path.substr(9))) {
                    keep.insert(path.substr(9));
                    keep.insert(path.substr(9) + ".meta");
                }
            }
            return keep;
        }

        // One index update can take a whole parked folder. A folder that a file moves out of needs one for each
        // part, since the index still has that file at its old place then.
        [[nodiscard]] std::string record_root(
          const std::set<std::string> &parked, const std::set<std::string> &moved, const std::string &name
        ) {
            bool inside = false;
            for (auto slash = name.find('/'); slash != std::string::npos; slash = name.find('/', slash + 1)) {
                const auto folder = name.substr(0, slash);
                inside = inside || parked.contains(folder);
                const auto at = moved.lower_bound(folder + "/");
                if (inside && (at == moved.end() || !at->starts_with(folder + "/"))) {
                    return folder;
                }
            }
            return name;
        }

        [[nodiscard]] core::result<void> route(const history &saved, const std::string &name) {
            const auto path = (saved.root.assets / native(name)).lexically_relative(saved.root.project);
            return vfs::move_native_entry_below(saved.root.project, path,
              path.parent_path() / core::uuid::generate().to_string(), vfs::native_move::CHECK);
        }

        struct parked_file {
            std::string key = "";
            std::filesystem::path path = {};
            vfs::native_file_identity state = {};
            std::optional<std::string> digest = {};
        };

        // A link goes as a link. Only its own target text is read, never what is there.
        [[nodiscard]] core::result<void> inspect_parked(
          duplicating::inventory &files, std::vector<parked_file> &pending,
          const std::filesystem::path &path, const std::string &key
        ) {
            CONJURE_TRY_ASSIGN(const auto kind, vfs::native_kind_of(path));
            if (kind == vfs::native_entry_kind::LINK) {
                std::error_code error = {};
                const auto target = std::filesystem::read_symlink(core::native_path(path), error);
                files.emplace(key, "link " + (error ? std::string{} : text(target)));
                return core::status::success();
            }
            if (kind == vfs::native_entry_kind::REGULAR_FILE) {
                pending.push_back({key, path});
                return core::status::success();
            }
            if (kind != vfs::native_entry_kind::DIRECTORY) {
                return changed(key);
            }
            files.emplace(key, "folder");
            CONJURE_TRY_ASSIGN(const auto children, vfs::list_native_directory(path));
            for (const auto &child : children) {
                CONJURE_TRY(inspect_parked(files, pending, child.path, key + "/" + text(child.path.filename())));
            }
            return core::status::success();
        }

        // Reading gigabytes takes a while, so a file nothing touched since it was read keeps its digest. The change
        // time tells, as no program can set it back. A folder's move leaves it alone in the files inside. A file that
        // moved by itself has a new one and is read again, and so is any file on a drive that can't tell files apart.
        [[nodiscard]] core::result<void> read_contents(
          editor_context &context, const history &saved, std::vector<parked_file> &pending
        ) {
            const auto read = [&](usize begin, usize end) {
                for (usize index = begin; index < end; ++index) {
                    auto &file = pending[index];
                    // Asked before reading, so a write meanwhile shows the next time.
                    const auto state = vfs::identify_native_file(file.path);
                    if (!state.has_value()) {
                        continue;
                    }
                    file.state = state.value();
                    const auto before = saved.states.find(file.key);
                    if (before != saved.states.end() && file.state.stableFileNumber && file.state.changeTime != 0 &&
                        before->second.changeTime == file.state.changeTime &&
                        before->second.same_file_and_time(file.state)) {
                        file.digest = saved.contents.at(file.key);
                        continue;
                    }
                    auto digest = duplicating::file_contents(file.path);
                    if (digest.has_value()) {
                        file.digest = std::move(digest).value();
                    }
                }
            };
            if (auto *jobs = context.engine_context().jobs; jobs != nullptr) {
                jobs->parallel_for(pending.size(), 1, read);
            } else {
                read(0, pending.size());
            }
            for (const auto &file : pending) {
                if (!file.digest) {
                    return changed(file.key);
                }
            }
            return core::status::success();
        }

        [[nodiscard]] core::result<duplicating::inventory> contents(
          editor_context &context, const history &saved, const std::filesystem::path &stage, bool undo,
          std::map<std::string, vfs::native_file_identity> *states = nullptr
        ) {
            duplicating::inventory files = {};
            std::vector<parked_file> pending = {};
            for (usize index = 0; index < saved.parked.size(); ++index) {
                const auto &name = saved.parked[index].name;
                if (!undo) {
                    CONJURE_TRY(route(saved, name));
                }
                const auto path = undo ? stage / std::to_string(index) : saved.root.assets / native(name);
                CONJURE_TRY(inspect_parked(files, pending, path, name));
            }
            CONJURE_TRY(read_contents(context, saved, pending));
            for (auto &file : pending) {
                if (states != nullptr) {
                    states->emplace(file.key, file.state);
                }
                files.emplace(std::move(file.key), std::move(*file.digest));
            }
            for (const auto &[from, to] : saved.transfers) {
                const auto &live = undo ? to : from;
                CONJURE_TRY(route(saved, live));
                // Someone may work on a moved file by now. It follows the step with whatever it holds. The journal
                // still checks a moved document byte for byte.
                files[from] = "moved";
            }
            return files;
        }

        // The places that name the items, a digest for each file. The open scene's own places are apart from its
        // file, which can change its name or lag behind.
        [[nodiscard]] std::map<std::string, u64> references(const inventory &items, bool openScene) {
            std::map<std::string, std::vector<std::string>> facts = {};
            for (const auto &[key, entry] : items) {
                facts[OPEN_SCENE].push_back(key + ":" + entry.path);
                for (const auto &use : entry.sites) {
                    const bool live = !use.entity.empty();
                    if (!live || openScene) {
                        facts[live ? OPEN_SCENE : use.owner].push_back(std::format("{} {} {} {} {}", key,
                          use.entity, use.component, use.pointer, use.reason));
                    }
                }
            }
            std::map<std::string, u64> digests = {};
            for (auto &[owner, uses] : facts) {
                std::ranges::sort(uses);
                auto digest = core::hash::FNV1A64_OFFSET_BASIS;
                for (const auto &fact : uses) {
                    digest = core::hash::fnv1a64(std::format("{}:{}", fact.size(), fact), digest);
                }
                digests.emplace(owner, digest);
            }
            return digests;
        }

        // Scripts are edited outside Conjure all the time. One that the step updated follows the move with whatever
        // else it says by now, as it does in asset.move.
        [[nodiscard]] bool follow_script(
          editor_context &context, const history &saved,
          const std::vector<std::pair<std::string, std::string>> &moves, moving::replacement &script
        ) {
            const auto now = moving::read_document(saved.root, script.name);
            const auto id = context.asset_database()->find_by_path("assets://" + script.name);
            if (!now.has_value() || id != script.scriptId) {
                return false;
            }
            if (now.value() == script.before) {
                return true;
            }
            moving::changes update = {};
            for (const auto &[from, to] : moves) {
                update.names.try_emplace(from, to);
            }
            if (!moving::visit_paths(update, script.name, now.value()).has_value()) {
                return false;
            }
            if (update.scripts.empty()) {
                return false;
            }
            script.before = std::move(update.scripts.front().before);
            script.after = std::move(update.scripts.front().after);
            return true;
        }

        // All parts in one step, so that a folder of many files writes the index file once.
        [[nodiscard]] core::result<void> index(
          assets::asset_database &database, const history &saved, bool restore
        ) {
            std::vector<const assets::asset_database::folder_records *> parts = {};
            for (const auto &record : saved.records) {
                parts.push_back(&record);
            }
            return database.move_folders(parts, restore, [] { return core::status::success(); });
        }

        [[nodiscard]] core::result<void> run_batch(
          command_invocation &invocation, const history &saved, const std::filesystem::path &stage,
          bool undo, bool first, bool savedOver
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
            const auto slot = stage.lexically_relative(root.project);
            for (auto &entry : entries) {
                const auto from = native(entry.from);
                const auto to = native(entry.to);
                CONJURE_TRY(vfs::move_native_entry_below(root.project, from, to, vfs::native_move::CHECK));
                // Only what goes to the slot or comes from it may be a link. A file moves to its new place as a file.
                const bool parks = from.parent_path() == slot || to.parent_path() == slot;
                CONJURE_TRY_ASSIGN(entry.identity, moving::identity(root.project / from, entry.folder, parks));
            }
            // Saving the open scene rewrites its file, or writes another one. Its live components are the current
            // version then: they carry the change, and the next save writes it.
            const auto &openScene = context.scene_path();
            const bool edits = std::ranges::any_of(documents, [&](const auto &doc) {
                return "assets://" + doc.name == saved.scene;
            });
            bool unsaved = saved.dirty || openScene != saved.scene || !edits;
            for (auto doc = documents.begin(); !first && doc != documents.end();) {
                const auto path = "assets://" + doc->name;
                bool applies = true;
                if (core::str::iends_with(doc->name, ".cs")) {
                    applies = follow_script(context, saved, files, *doc);
                } else if (path == openScene || (savedOver && path == saved.scene)) {
                    CONJURE_TRY_ASSIGN(const auto current, moving::read_document(root, doc->name));
                    applies = current == doc->before;
                    unsaved = unsaved || !applies;
                }
                doc = applies ? doc + 1 : documents.erase(doc);
            }
            // Also invalidate the cooked copies of the base's paths in surviving derived widgets.
            // relocate_sources takes the names from before this exchange, including on Undo.
            std::vector<std::string> rewritten = {};
            for (const auto &name : saved.inherited) {
                rewritten.push_back(name);
                if (undo) {
                    for (const auto &[from, to] : saved.relocations) {
                        if (from == name) {
                            rewritten.back() = to;
                            break;
                        }
                    }
                }
            }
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
            bool indexed = false;
            bool live = false;
            const moving::copy_batch batch = {
                saved.slot->name(),
                [&]() -> core::result<void> {
                    CONJURE_TRY(index(database, saved, undo));
                    indexed = true;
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
                if (indexed) {
                    CONJURE_TRY(index(database, saved, !undo));
                }
                if (live) {
                    CONJURE_TRY(apply_live(context, saved, !undo));
                }
                return support::io_error(std::string(result.get_error().message()));
            }
            if (edited) {
                *context.project() = std::move(*edited);
            }
            if (auto *autosave = scene_autosave::get(context); autosave != nullptr) {
                for (const auto &doc : documents) {
                    autosave->source_rewritten("assets://" + doc.name, doc.before, doc.after);
                }
            }
            if (!saved.live.empty() || saved.inText) {
                context.set_scene_dirty(unsaved);
            }
            store.set_copy_parked(*saved.slot, saved.bytes, !undo);
            context.note_asset_folders_changed();
            return core::status::success();
        }

    }   // namespace

    core::result<void> check_rest(const plan &work) {
        const auto keep = staying(work);
        if (work.folder.empty() || keep.empty()) {
            return core::status::success();
        }
        history trial = {};
        trial.root = work.moves.root;
        for (const auto &entry : work.moves.entries) {
            trial.transfers.emplace_back(entry.from, entry.to);
        }
        return select_roots(trial, keep, work.folder.substr(9));
    }

    core::result<void> prepare_files(editor_context &context, plan &work, history &saved) {
        auto &database = *context.asset_database();
        saved.targets = std::move(work.targets);
        saved.folder = work.folder;
        saved.relocations = work.moves.paths;
        for (const auto &entry : work.moves.entries) {
            saved.transfers.emplace_back(entry.from, entry.to);
        }
        const auto keep = staying(work);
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
        std::set<std::string> parked = {};
        for (const auto &item : saved.parked) {
            parked.insert(item.name);
        }
        std::set<std::string> moved = {};
        for (const auto &item : saved.transfers) {
            moved.insert(item.first);
        }
        std::set<std::string> captured = {};
        for (const auto &path : work.removed) {
            const auto name = path.substr(9);
            const auto id = database.find_by_path(path);
            if (id && !work.items.contains(id->to_string())) {
                return changed(path);
            }
            // A name with '#' never has a record, and capture_folder() takes none.
            const auto place = record_root(parked, moved, name);
            if (place.find('#') == std::string::npos && captured.insert(place).second) {
                CONJURE_TRY_ASSIGN(auto record, database.capture_folder("assets://" + place));
                saved.records.push_back(std::move(record));
            }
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
                if (kind != vfs::native_entry_kind::REGULAR_FILE && kind != vfs::native_entry_kind::LINK) {
                    return changed(leaf);
                } else if (work.folder.empty()) {
                    CONJURE_TRY(select_roots(saved, keep, leaf));
                }
            }
        }
        saved.uses = references(work.items, !saved.closeScene);
        CONJURE_TRY_ASSIGN(saved.contents, contents(context, saved, {}, false, &saved.states));
        for (const auto &[name, stamp] : saved.contents) {
            if (stamp != "moved" && stamp != "folder" && !stamp.starts_with("link ")) {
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

    core::result<void> exchange(
      command_invocation &invocation, const history &saved, bool undo, bool first, bool sceneStayed
    ) {
        auto &context = invocation.context;
        const auto &root = saved.root;
        if (context.project()->root_directory() != root.project ||
            context.project()->assets_directory() != root.assets ||
            context.project()->file_name() != root.projectFile || saved.slot->stored() != undo) {
            return changed(root.projectFile);
        }
        bool savedOver = undo;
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
            auto before = saved.uses;
            CONJURE_TRY_ASSIGN(const auto uses, inspect(context, saved.ids, saved.names, !sceneStayed));
            auto now = references(uses, true);
            // The open scene's components stand for its file. After a save under another name, the earlier file
            // needs no edit once it names nothing that goes.
            before.erase(context.scene_path());
            now.erase(context.scene_path());
            if (sceneStayed) {
                before.erase(OPEN_SCENE);
                now.erase(OPEN_SCENE);
            }
            savedOver = !now.contains(saved.scene);
            if (savedOver) {
                before.erase(saved.scene);
            }
            if (now != before) {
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
        CONJURE_TRY_ASSIGN(const auto now, contents(context, saved, stage, undo));
        if (now != saved.contents) {
            return changed(saved.folder.empty() ? *saved.names.begin() : saved.folder);
        }
        if (!undo) {
            CONJURE_TRY(vfs::create_native_directory(stage));
        }
        const auto applied = run_batch(invocation, saved, stage, undo, first, savedOver);
        if (undo == applied.has_value()) {
            duplicating::clean_stage(root.project, stage, false);
        }
        return applied;
    }

}   // namespace conjure::editor::resolving
