#include "editor/core/commands/asset_duplicate.h"

#include "editor/core/commands/command_support.h"
#include "editor/core/undo_payload_store.h"
#include "conjure/editor/background_imports.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/undo_stack.h"

#include "conjure/assets/asset_meta.h"
#include "conjure/core/hash.h"
#include "conjure/core/log.h"
#include "conjure/core/native_path.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/engine/project.h"

#include <algorithm>
#include <format>
#include <fstream>
#include <span>
#include <utility>

namespace conjure::editor::duplicating {

    namespace {

        namespace vfs = core::vfs;
        using moving::native;
        using moving::text;
        using support::invalid_args;

        // The importer only appends parts to its sidecar. Compare the original portion, without changing
        // the file (a parked copy needs the new ids again on Redo). Even a reformat must still refuse.
        [[nodiscard]] bool completed_sidecar(
          const history &saved, const copy_root &root, const std::filesystem::path &path, std::string_view expected
        ) {
            vfs::native_file_system files(path.parent_path(), true);
            const auto bytes = files.read_file(text(path.filename()));
            if (!bytes || bytes->empty()) {
                return false;
            }
            // read_text_file would strip a newly added byte order mark.
            const std::string_view contents(reinterpret_cast<const char *>(bytes->data()), bytes->size());
            auto meta = assets::parse_asset_meta(contents);
            if (!meta || assets::serialize_asset_meta(*meta) != contents ||
                std::find(saved.deferred.begin(), saved.deferred.end(), meta->id) == saved.deferred.end()) {
                return false;
            }
            const auto extra = std::erase_if(meta->subAssets, [&](const assets::sub_asset_entry &part) {
                return !root.records.contains(part.id);
            });
            const auto original = assets::serialize_asset_meta(*meta);
            return extra != 0 && std::format("{}-{:016x}", original.size(), core::hash::fnv1a64(original)) == expected;
        }

        // Replay compares file contents rather than file numbers. Another Undo step
        // can restore exactly the same bytes with an atomic replacement.
        [[nodiscard]] core::result<void> inspect(
          inventory &contents, const std::filesystem::path &path, const std::string &key,
          const history &saved, const copy_root &root
        ) {
            CONJURE_TRY_ASSIGN(const auto type, vfs::native_kind_of(path));
            if (type == vfs::native_entry_kind::DIRECTORY) {
                contents.emplace(key, "folder");
                CONJURE_TRY_ASSIGN(const auto children, vfs::list_native_directory(path));
                for (const auto &child : children) {
                    const auto name = key + "/" + text(child.path.filename());
                    CONJURE_TRY(inspect(contents, child.path, name, saved, root));
                }
                return core::status::success();
            }
            if (type != vfs::native_entry_kind::REGULAR_FILE) {
                return changed(text(path));
            }
            CONJURE_TRY_ASSIGN(contents[key], file_contents(path));
            if (!saved.deferred.empty() && key.ends_with(".meta")) {
                const auto prior = saved.contents.find(key);
                if (prior != saved.contents.end() && contents[key] != prior->second &&
                    completed_sidecar(saved, root, path, prior->second)) {
                    contents[key] = prior->second;
                }
            }
            return core::status::success();
        }

        [[nodiscard]] core::result<inventory> snapshot(
          const history &saved, const std::filesystem::path &base, bool parked
        ) {
            inventory contents = {};
            for (usize index = 0; index < saved.roots.size(); ++index) {
                const auto &root = saved.roots[index];
                const auto name = parked ? std::to_string(index) : root.to;
                CONJURE_TRY(inspect(contents, base / native(name), root.to, saved, root));
                const auto side = base / native(name + ".meta");
                if (root.sidecar) {
                    CONJURE_TRY(inspect(contents, side, root.to + ".meta", saved, root));
                } else {
                    const auto occupant = vfs::native_kind_of(side);
                    if (occupant.has_value() || occupant.get_error().generic_code() != core::error_code::NOT_FOUND) {
                        return changed(root.to);
                    }
                }
            }
            return contents;
        }

        // Import side by side, like the sources that wait at project start, and with their limit on the bytes that
        // one batch may hold. All the ids are new, so nothing has loaded them or failed to.
        [[nodiscard]] core::result<void> import_copies(
          editor_context &context, assets::asset_database &database, std::span<const assets::asset_id> ids
        ) {
            auto *jobs = context.engine_context().jobs;
            if (jobs == nullptr) {
                return support::not_available("no job system to import with");
            }
            constexpr u64 BATCH_BYTES = assets::deferred_import_limits{}.sourceBytes;
            while (!ids.empty()) {
                usize count = 0;
                u64 bytes = 0;
                while (count < ids.size()) {
                    const auto record = database.find(ids[count]);
                    const u64 size = record ? record->sourceSize : 0;
                    if (count != 0 && size > BATCH_BYTES - bytes) {
                        break;
                    }
                    bytes += std::min(size, BATCH_BYTES);
                    ++count;
                }
                const auto batch = ids.first(count);
                ids = ids.subspan(count);
                const auto imported = database.import(batch, *jobs);
                if (!imported.has_value()) {
                    return support::wrap(imported.get_error());
                }
                if (!imported.value().failures.empty()) {
                    const auto &failure = imported.value().failures.front();
                    return invalid_args(std::format("import of '{}' failed: {}", failure.assetPath, failure.message));
                }
            }
            return core::status::success();
        }

        [[nodiscard]] core::result<void> register_copies(plan &work, editor_context &context) {
            auto &database = *context.asset_database();
            // Register all identities before cooking, so a generated prefab can find its model.
            for (const auto &file : work.sources) {
                if (file.id.is_null()) {
                    continue;
                }
                CONJURE_TRY_ASSIGN(const auto id, database.add_file(
                  "assets://" + file.target, assets::meta_policy::REQUIRE_EXISTING
                ));
                if (id != file.id) {
                    return changed(file.target);
                }
            }
            std::vector<assets::asset_id> ids = {};
            usize beforePrefabs = 0;
            for (const bool prefabs : {false, true}) {
                if (prefabs) {
                    beforePrefabs = ids.size();
                }
                for (const auto &file : work.sources) {
                    if (file.id.is_null() || core::str::iends_with(file.path, ".prefab.json") != prefabs) {
                        continue;
                    }
                    const auto record = database.find(file.id);
                    if (!record || record->relativePath != file.target) {
                        return changed(file.target);
                    }
                    if (record->status != assets::asset_record_status::NO_IMPORTER) {
                        ids.push_back(file.id);
                    }
                }
            }
            if (ids.size() > background_imports::A_HANDFUL) {
                if (context.engine_context().jobs == nullptr) {
                    return support::not_available("no job system to import with");
                }
                // Start only once the move has committed and the full Undo step fits. Redo restores the
                // same, still stale records, even for sources that had already finished before Undo.
                if (beforePrefabs < ids.size()) {
                    work.saved->firstPrefab = ids[beforePrefabs];
                }
                work.saved->deferred = std::move(ids);
                return core::status::success();
            }
            const std::span<const assets::asset_id> sources(ids);
            CONJURE_TRY(import_copies(context, database, sources.first(beforePrefabs)));
            return import_copies(context, database, sources.subspan(beforePrefabs));
        }

        [[nodiscard]] core::result<void> record_copies(
          plan &work, editor_context &context, const command_outcome &outcome
        ) {
            CONJURE_TRY(register_copies(work, context));
            auto &saved = *work.saved;
            for (auto &root : saved.roots) {
                CONJURE_TRY_ASSIGN(root.records, context.asset_database()->capture_folder("assets://" + root.to));
            }
            CONJURE_TRY_ASSIGN(saved.contents, snapshot(saved, work.location.assets, false));
            // An importer may refresh metadata while cooking. Charge what will actually be parked.
            saved.bytes = 0;
            for (const auto &[name, stamp] : saved.contents) {
                if (stamp != "folder") {
                    CONJURE_TRY_ASSIGN(const auto file, vfs::identify_native_file(work.location.assets / native(name)));
                    saved.bytes += file.size;
                }
            }
            auto size = undo_stack::size_of(outcome.label, *outcome.replay, *outcome.inverse);
            size.disk = saved.bytes;
            if (!context.undo().fits(size)) {
                return invalid_args("This copy exceeds the Undo limit. Duplicate fewer files at once.");
            }
            return core::status::success();
        }

        // All copies in one step, so that a large set writes the index file once.
        [[nodiscard]] core::result<void> index_step(
          assets::asset_database &database, const history &saved, bool restore
        ) {
            std::vector<const assets::asset_database::folder_records *> copies = {};
            for (const auto &root : saved.roots) {
                copies.push_back(&root.records);
            }
            return database.move_folders(
              copies, restore, []() { return core::status::success(); }, !saved.deferred.empty()
            );
        }

        // First publication can fail part way through adding the records. Capture what was
        // actually registered, including any new sub-assets, before dropping those entries.
        [[nodiscard]] core::result<void> rollback_index(
          assets::asset_database &database, const history &saved, bool indexed, bool undo, bool first
        ) {
            if (!indexed) {
                return core::status::success();
            }
            if (!first) {
                CONJURE_TRY(index_step(database, saved, undo));
                if (undo && !saved.deferred.empty()) {
                    database.defer_copies(saved.deferred, saved.firstPrefab);
                }
                return core::status::success();
            }
            for (const auto &root : saved.roots) {
                CONJURE_TRY_ASSIGN(const auto records, database.capture_folder("assets://" + root.to));
                CONJURE_TRY(database.move_folder(records, false, []() { return core::status::success(); }));
            }
            return core::status::success();
        }

        [[nodiscard]] core::result<void> exchange(
          editor_context &context, const history &saved, const std::filesystem::path &stage, bool undo,
          plan *first, const command_outcome &outcome
        ) {
            const auto &project = *context.project();
            const moving::location base{project.root_directory(), project.assets_directory(), project.file_name()};
            auto &store = context.undo_payloads();
            auto &database = *context.asset_database();
            std::vector<moving::transfer> moves = {};
            const auto add = [&](const std::string &name, const std::string &slot, bool folder) -> core::result<void> {
                auto from = (stage / native(slot)).lexically_relative(base.project);
                auto to = (base.assets / native(name)).lexically_relative(base.project);
                if (undo) {
                    std::swap(from, to);
                }
                CONJURE_TRY(vfs::move_native_entry_below(base.project, from, to, vfs::native_move::CHECK));
                CONJURE_TRY_ASSIGN(const auto id, moving::identity(base.project / from, folder));
                moves.push_back({.from = text(from), .to = text(to), .identity = id, .folder = folder});
                return core::status::success();
            };
            for (usize index = 0; index < saved.roots.size(); ++index) {
                const auto &root = saved.roots[index];
                const auto slot = std::to_string(index);
                if (root.sidecar) {
                    CONJURE_TRY(add(root.to + ".meta", slot + ".meta", false));
                } else if (!undo) {
                    const auto extra = vfs::native_kind_of(base.assets / native(root.to + ".meta"));
                    if (extra.has_value() || extra.get_error().generic_code() != core::error_code::NOT_FOUND) {
                        return changed(root.to);
                    }
                }
                CONJURE_TRY(add(root.to, slot, root.folder));
            }
            bool indexed = false;
            const moving::copy_batch batch = {
                saved.slot->name(),
                [&]() -> core::result<void> {
                    if (first) {
                        indexed = true;
                        return record_copies(*first, context, outcome);
                    }
                    CONJURE_TRY(index_step(database, saved, !undo));
                    indexed = true;
                    return core::status::success();
                }
            };
            // Until the note is gone, a start after a crash moves the copies back into their slot. The saved index
            // must not name them before that. Holding it also writes it once instead of twice for every file.
            if (first) {
                database.hold_snapshot();
            }
            const auto applied = moving::apply(store, base, moves, {}, &batch);
            if (first) {
                const auto written = database.release_snapshot();
                if (!written.has_value()) {
                    CONJURE_LOG_WARN(LOG_EDITOR, "{}", written.get_error().message());
                }
            }
            if (!applied.has_value()) {
                if (moving::pending(stage.parent_path())) {
                    // Recovery now owns the slot, even if the failed history step is dropped.
                    store.set_copy_parked(*saved.slot, 0, false);
                }
                CONJURE_TRY(rollback_index(database, saved, indexed, undo, first != nullptr));
                return support::io_error(std::string(applied.get_error().message()));
            }
            store.set_copy_parked(*saved.slot, saved.bytes, undo);
            if (!undo && !saved.deferred.empty()) {
                database.defer_copies(saved.deferred, saved.firstPrefab);
            }
            context.note_asset_folders_changed();
            return core::status::success();
        }

        [[nodiscard]] command_outcome result_of(const history &saved) {
            command_outcome outcome = {};
            outcome.label = "Duplicate assets";
            auto copies = core::json::document::array();
            for (const auto &root : saved.roots) {
                copies.push_back(core::json::object({
                  {"from", "assets://" + root.from}, {"to", "assets://" + root.to}
                }));
            }
            outcome.result = core::json::object({{"files", saved.files}, {"copies", copies}});
            return outcome;
        }

    }   // namespace

    usize history::memory() const noexcept {
        usize total = sizeof(history) + roots.capacity() * sizeof(copy_root);
        total += deferred.capacity() * sizeof(assets::asset_id);
        for (const auto &root : roots) {
            total += root.from.capacity() + root.to.capacity() + root.records.memory();
        }
        for (const auto &[path, stamp] : contents) {
            total += sizeof(inventory::value_type) + 4 * sizeof(void *) + path.capacity() + stamp.capacity();
        }
        return total;
    }

    core::result<std::string> file_contents(const std::filesystem::path &path) {
        std::ifstream stream(core::native_path(path), std::ios::binary);
        if (!stream) {
            return changed(text(path));
        }
        u64 hash = core::hash::FNV1A64_OFFSET_BASIS;
        u64 length = 0;
        std::vector<char> buffer(65536);
        while (stream) {
            stream.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
            const usize count = static_cast<usize>(stream.gcount());
            length += count;
            hash = core::hash::fnv1a64(std::string_view(buffer.data(), count), hash);
        }
        if (!stream.eof() || stream.bad()) {
            return changed(text(path));
        }
        return std::format("{}-{:016x}", length, hash);
    }

    void clean_stage(const std::filesystem::path &project, const std::filesystem::path &stage, bool unfinished) {
        if (stage.empty() || moving::pending(stage.parent_path())) {
            return;
        }
        const auto removed = vfs::remove_native_entry_below(
          project, stage.lexically_relative(project),
          unfinished ? vfs::native_cleanup::TREE : vfs::native_cleanup::ENTRY
        );
        if (!removed.has_value()) {
            CONJURE_LOG_WARN(LOG_EDITOR, "Undo will clean up '{}': {}", text(stage), removed.get_error().message());
        }
    }

    core::result<command_outcome> publish(editor_context &context, plan &work) {
        CONJURE_TRY(check_inputs(work, context));
        auto &saved = *work.saved;
        auto outcome = result_of(saved);
        auto paths = core::json::document::array();
        for (const auto &root : saved.roots) {
            paths.push_back("assets://" + root.from);
        }
        auto args = core::json::object({{"assets", paths}});
        outcome.inverse = command_inverse{"asset.duplicate", args};
        outcome.replay = command_request{"asset.duplicate", std::move(args)};
        outcome.replay->payloads.push_back(saved.slot);
        keep_copy(*outcome.inverse, work.saved);
        CONJURE_TRY(exchange(context, saved, work.stage, false, &work, outcome));
        return outcome;
    }

    core::result<command_outcome> replay(editor_context &context, const history &saved, bool undo) {
        CONJURE_TRY(check_available(context, undo && !saved.deferred.empty()));
        const auto pending = ", " + context.pending_import_files() + ", ";
        auto &database = *context.asset_database();
        for (const auto &root : saved.roots) {
            CONJURE_TRY(support::require_writable(context, "assets://" + root.to));
            if (pending.find(", assets://" + root.to + ", ") != std::string::npos ||
                pending.find(", assets://" + root.to + "/") != std::string::npos) {
                return changed(root.to);
            }
            if (!undo) {
                CONJURE_TRY(database.check_folder_restore(root.records));
            }
        }
        if (undo && context.has_scene()) {
            for (const auto &[name, stamp] : saved.contents) {
                if (core::str::iends_with(name, ".scene.json")) {
                    const auto id = database.find_by_path("assets://" + name);
                    if (id && context.is_open_scene(*id)) {
                        return invalid_args("Close the copied scene before undoing Duplicate.");
                    }
                }
            }
        }
        CONJURE_TRY_ASSIGN(const auto session, context.undo_payloads().move_session());
        const auto stage = session / native(saved.slot->name());
        const auto live = context.project()->assets_directory();
        if (saved.slot->stored() == undo) {
            return changed(saved.roots.front().to);
        }
        if (!undo) {
            CONJURE_TRY(moving::identity(stage, true));
        }
        const vfs::native_file_system inputs(undo ? live : stage);
        if (undo) {
            for (const auto &item : saved.contents) {
                if (is_read_only_file(inputs, item.first)) {
                    return invalid_args(std::format(
                      "'{}' is read-only. Make it writable before undoing Duplicate.", item.first
                    ));
                }
            }
        }
        CONJURE_TRY_ASSIGN(const auto contents, snapshot(saved, undo ? live : stage, !undo));
        if (contents != saved.contents) {
            return changed(saved.roots.front().to);
        }
        if (undo) {
            CONJURE_TRY(vfs::create_native_directory(stage));
        }
        auto outcome = result_of(saved);
        outcome.skipRecording = true;
        const auto moved = exchange(context, saved, stage, undo, nullptr, outcome);
        if (undo != moved.has_value()) {
            clean_stage(context.project()->root_directory(), stage, false);
        }
        if (!moved.has_value()) {
            return moved.get_error();
        }
        return outcome;
    }

}   // namespace conjure::editor::duplicating
