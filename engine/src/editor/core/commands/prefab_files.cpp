#include "editor/core/commands/prefab_files.h"

#include "editor/core/commands/command_support.h"
#include "editor/core/commands/model_base.h"
#include "editor/core/prefab_follow.h"
#include "editor/core/scene_autosave.h"
#include "editor/core/undo_payload_store.h"
#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/undo_stack.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/core/clock.h"
#include "conjure/core/hash.h"
#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/scene/prefab_nested.h"

#include <algorithm>
#include <format>
#include <optional>
#include <set>
#include <span>
#include <utility>

namespace conjure::editor::filing {

    namespace {

        [[nodiscard]] std::span<const std::byte> bytes_of(std::string_view text) noexcept {
            return std::as_bytes(std::span(text.data(), text.size()));
        }

        [[nodiscard]] std::string text_of(std::span<const std::byte> bytes) {
            return std::string(reinterpret_cast<const char *>(bytes.data()), bytes.size());
        }

        /// <summary>
        /// Whether the file is one the step converted beside the change itself. The other files of a step are the
        /// change: they go together, and the open scene's text with them.
        /// </summary>
        [[nodiscard]] bool is_converted(role is) noexcept {
            return is == role::CONVERTED || is == role::CONVERTED_SCENE;
        }

        [[nodiscard]] bool has_converted(const history &saved) noexcept {
            return std::ranges::any_of(saved.files, [](const file &entry) {
                return is_converted(entry.is);
            });
        }

        /// <summary>
        /// Whether 'text' is a prefab or a scene that names the prefabs in it.
        /// </summary>
        [[nodiscard]] bool names_its_prefabs(std::string_view text) {
            const core::result<core::json::document> parsed = core::json::document::parse(text);
            return parsed.has_value() && parsed.value().root().is_object() &&
              parsed.value().root()["version"].as_u64() == scene::NESTED_FORMAT_VERSION;
        }

        /// <summary>
        /// Whether the file at the asset path 'path' can be read and names the prefabs in it.
        /// </summary>
        [[nodiscard]] bool names_prefabs_at(assets::asset_database &database, const std::string &path) {
            const core::result<std::string> onDisk = support::file_path_for(database, path);
            if (!onDisk.has_value()) {
                return false;
            }
            const core::result<std::vector<std::byte>> bytes = database.vfs().read_file(onDisk.value());
            return bytes.has_value() && names_its_prefabs(text_of(bytes.value()));
        }

        [[nodiscard]] core::error changed_since(std::string_view path) {
            return core::make_error(
              protocol_error_code::STALE_STATE,
              "'{}' was changed by another program since, so the step is left as it is",
              path
            );
        }

        /// <summary>
        /// Where the asset of a step's file lives now, when that is no longer the step's path. Empty otherwise, and
        /// for a file whose asset nobody recorded.
        /// </summary>
        [[nodiscard]] std::string moved_to(const assets::asset_database &database, const file &entry) {
            if (entry.id.is_null()) {
                return {};
            }
            const std::optional<std::string> now = database.asset_path_of(entry.id);
            return now.has_value() && *now != entry.path ? *now : std::string();
        }

        /// <summary>
        /// True when the file at a step's path is not the asset the step wrote any more: the database has another
        /// asset there, or the .meta beside the file names another, or is gone. The bytes say nothing about that:
        /// a copy of the file under another id has the same.
        /// </summary>
        [[nodiscard]] bool is_replaced(assets::asset_database &database, const file &entry, std::string_view onDisk) {
            if (entry.id.is_null()) {
                return false;
            }
            const std::optional<assets::asset_id> there = database.find_by_path(entry.path);
            if (there.has_value() && *there != entry.id) {
                return true;
            }
            const core::result<assets::asset_meta> meta =
              assets::read_asset_meta(database.vfs(), assets::meta_path_of(onDisk));
            return !meta.has_value() || meta.value().id != entry.id;
        }

        /// <summary>
        /// What History says once about the files a run did not touch, and what the person can do about it.
        /// </summary>
        void warn_left(
          const history &saved,
          bool undo,
          std::span<const std::string> left,
          bool sceneLeft
        ) {
            std::string files = "";
            for (usize index = 0; index < left.size(); ++index) {
                if (index != 0) {
                    const std::string_view beforeLast = left.size() == 2 ? " and " : ", and ";
                    files += index + 1 == left.size() ? beforeLast : ", ";
                }
                files += left[index];
            }
            const std::string_view which = left.size() == 1 ? "put the file back as it was" :
                                                               "put the files back as they were";
            CONJURE_LOG_WARN(
              LOG_EDITOR,
              "{} of '{}' did not touch {}{}. To {} as well, {}, press {}, and then {}.",
              undo ? "Undo" : "Redo",
              saved.label,
              files,
              sceneLeft ? ", or what the step did to the open scene" : "",
              undo ? "take that back" : "make that again",
              which,
              undo ? "Redo" : "Undo",
              undo ? "Undo" : "Redo"
            );
        }

        /// <summary>
        /// The text of one side of a file, from memory or from the undo folder.
        /// </summary>
        [[nodiscard]] core::result<std::string> read_side(
          editor_context &context,
          const contents &side,
          std::string_view path
        ) {
            if (side.stored == nullptr || !side.text.empty() || side.bytes == 0) {
                return side.text;
            }
            core::result<std::vector<std::byte>> kept = context.undo_payloads().read(*side.stored, path);
            if (!kept.has_value()) {
                return support::io_error(std::string(kept.get_error().message()));
            }
            return text_of(kept.value());
        }

        /// <summary>
        /// One file of a run: what it holds now, and what the run writes into it.
        /// </summary>
        struct write {
            const file *entry = nullptr;
            std::string onDisk = "";    // the file's path, as the asset database's file system takes it
            std::string was = "";
            std::string becomes = "";
            u64 size = 0;               // of the file right before 'was' was read
            u64 writeTime = 0;          // and when it was written last, as the file system says it
            bool written = false;
        };

        /// <summary>
        /// A step has written a scene's file itself. For the open scene's file that is no change from outside, so
        /// its recovery copy still finds its file.
        /// </summary>
        void tell_autosave(editor_context &context, const write &item, bool back) {
            if (item.entry->is != role::CONVERTED_SCENE) {
                return;
            }
            if (scene_autosave *autosave = scene_autosave::get(context); autosave != nullptr) {
                autosave->source_rewritten(
                  item.entry->path, back ? item.becomes : item.was, back ? item.was : item.becomes
                );
            }
        }

        /// <summary>
        /// Writes back what a run wrote, the last file first. A file that cannot be put back gets one ERROR that
        /// says where its contents of before are. Whether every file is back.
        /// </summary>
        [[nodiscard]] bool write_back(
          editor_context &context,
          assets::asset_database &database,
          std::span<write> writes
        ) {
            bool whole = true;
            for (usize index = writes.size(); index != 0; --index) {
                write &item = writes[index - 1];
                if (!item.written) {
                    continue;
                }
                // A file another program wrote since the run put its text there is that program's now: it stays,
                // and what it held before the run goes where the contents of a file go that can't be put back.
                const auto put_back = [&]() -> core::result<void> {
                    const core::result<std::vector<std::byte>> installed = database.vfs().read_file(item.onDisk);
                    if (!installed.has_value() || text_of(installed.value()) != item.becomes) {
                        return core::make_error(
                          protocol_error_code::STALE_STATE, "another program changed it meanwhile"
                        );
                    }
                    return database.vfs().write_file_atomic(item.onDisk, bytes_of(item.was));
                };
                const core::result<void> back = put_back();
                if (back.has_value()) {
                    support::note_asset_write(context, item.entry->path, bytes_of(item.was));
                    tell_autosave(context, item, true);
                    item.written = false;
                    continue;
                }
                // Undo's folder takes the contents, and gives them to the project's .conjure/recovered folder under
                // the file's own name, which the Console then says.
                undo_payload_store &store = context.undo_payloads();
                const std::shared_ptr<undo_payload> rescued = store.reserve(undo_payload_use::COPY, item.entry->path);
                const core::result<void> kept = store.store(*rescued, bytes_of(item.was));
                CONJURE_LOG_ERROR(
                  LOG_EDITOR,
                  "'{}' could not be put back ({}). {}",
                  item.entry->path,
                  back.get_error().message(),
                  kept.has_value() ? "Its contents of before are in the project's .conjure/recovered folder."
                                   : "Its contents of before could not be kept either."
                );
                rescued->rescue();
                whole = false;
            }
            return whole;
        }

        /// <summary>
        /// The assets whose files a run wrote and that are imported with the step. A scene's file is not: nothing
        /// that is loaded is made from it.
        /// </summary>
        [[nodiscard]] std::vector<assets::asset_id> written_ids(std::span<const write> writes) {
            std::vector<assets::asset_id> ids = {};
            for (const write &item : writes) {
                if (item.written && !item.entry->id.is_null() && item.entry->is != role::CONVERTED_SCENE) {
                    ids.push_back(item.entry->id);
                }
            }
            return ids;
        }

        /// <summary>
        /// Imports the files a run wrote in one go. The first failure, with the file's name.
        /// </summary>
        [[nodiscard]] core::result<void> import_written(
          editor_context &context,
          assets::asset_database &database,
          std::span<const assets::asset_id> ids
        ) {
            if (ids.empty()) {
                return core::result<void>::success();
            }
            if (context.engine_context().jobs == nullptr) {
                return support::not_available("no job system to import with");
            }
            const core::result<assets::import_report> imported = database.import(ids, *context.engine_context().jobs);
            if (!imported.has_value()) {
                return support::io_error(std::string(imported.get_error().message()));
            }
            if (!imported.value().failures.empty()) {
                const assets::import_failure &failure = imported.value().failures.front();
                return support::io_error(std::format(
                  "'{}' could not be imported: {} ({} of {} file(s) failed)",
                  failure.assetPath,
                  failure.message,
                  imported.value().failures.size(),
                  ids.size()
                ));
            }
            const std::set<assets::asset_id> written(ids.begin(), ids.end());
            for (const assets::asset_id &id : ids) {
                support::refresh_imported_asset(context, id);
            }
            for (const assets::asset_id &changed : imported.value().changed) {
                if (!written.contains(changed)) {
                    support::refresh_imported_asset(context, changed);
                }
            }
            return core::result<void>::success();
        }

        // How long one wait for the open scene's prefabs takes at most, as a whole.
        constexpr f64 PREFAB_WAIT_SECONDS = 30.0;

        /// <summary>
        /// Waits for every prefab of the open scene that is being read again, and for those that hold one of them: a
        /// prefab that arrives sends the ones around it to be read again. The scene's text is then joined with what
        /// the files say now. The wait ends at the first prefab that is not there in time, and after
        /// PREFAB_WAIT_SECONDS at the latest: a file on a drive that does not answer must not hold the window for
        /// minutes. Such a prefab stays on its way, and the copies follow at the frame after it lands.
        /// </summary>
        void await_prefabs(editor_context &context) {
            assets::asset_manager *manager = context.assets();
            const std::shared_ptr<const scene::scene_text> kept = context.kept_scene_text();
            if (manager == nullptr || kept == nullptr) {
                return;
            }
            const auto on_its_way = [manager](const assets::asset_id &id) {
                const assets::asset_state state = manager->state_of(id);
                return state == assets::asset_state::QUEUED || state == assets::asset_state::LOADING ||
                       state == assets::asset_state::FINALISING || state == assets::asset_state::RELOADING;
            };
            const core::stopwatch watch = {};
            for (u32 round = 0; round <= scene::MAX_HIERARCHY_DEPTH; ++round) {
                bool waited = false;
                for (const scene::joined_version &version : kept->joinedWith) {
                    if (!on_its_way(version.prefab)) {
                        continue;
                    }
                    if (watch.elapsed_seconds() >= PREFAB_WAIT_SECONDS) {
                        return;
                    }
                    // A prefab that does not read stays as it was, and the scene shows what is published.
                    const core::result<assets::asset_handle> read =
                      manager->load_blocking(version.prefab, assets::blocking_load_warning::EXPECTED);
                    if (!read.has_value() && read.get_error().generic_code() == core::error_code::TIMEOUT) {
                        return;
                    }
                    waited = true;
                }
                if (!waited) {
                    return;
                }
            }
        }

        /// <summary>
        /// Reads the prefabs a run wrote that the open scene shows and that are not in memory. Such a prefab
        /// publishes nothing, so the scene would be brought to its text with the version of before the run.
        /// </summary>
        void read_shown(editor_context &context, std::span<const assets::asset_id> written) {
            assets::asset_manager *manager = context.assets();
            const std::shared_ptr<const scene::scene_text> kept = context.kept_scene_text();
            if (manager == nullptr || kept == nullptr) {
                return;
            }
            for (const assets::asset_id &id : written) {
                const bool shown = std::ranges::any_of(kept->joinedWith, [&id](const scene::joined_version &version) {
                    return version.prefab == id;
                });
                if (shown && manager->state_of(id) == assets::asset_state::UNLOADED) {
                    (void) manager->load_blocking(id, assets::blocking_load_warning::EXPECTED);
                }
            }
        }

        /// <summary>
        /// One run over the step's files and the scene's text, forwards or back. When it fails, every file and the
        /// scene are as they were before it.
        /// </summary>
        [[nodiscard]] core::result<void> run_files(
          command_invocation &invocation,
          history &saved,
          bool undo,
          bool first,
          std::shared_ptr<entity_links> *links,
          const draft_rejoin &rejoin
        ) {
            editor_context &context = invocation.context;
            assets::asset_database *database = context.asset_database();
            if (database == nullptr) {
                return support::not_available("the asset database is not available (cooked project or no project)");
            }
            // The rows of a step made in a running game are about that game's scene: Stop fits them to the scene
            // of before (settle_after_play), and this run writes the files alone.
            const bool textChanges = saved.rows.root().size() != 0 && !saved.waitsForStop;
            const bool sameScene = context.has_scene() && context.scene_generation() == saved.sceneGeneration;
            if (textChanges && (!support::steps_go_by_text(context) || !sameScene)) {
                return core::make_error(
                  protocol_error_code::STALE_STATE,
                  "{}: the scene the step was made in is not open any more, or it is being played",
                  saved.label
                );
            }

            // Every file is read before the first is written. History does not touch a file another program
            // changed, moved, or deleted since the step: it is that program's now, and the rest of the step still
            // goes. Only the first run stops there, as nothing is done yet.
            std::vector<write> writes = {};
            writes.reserve(saved.files.size());
            std::vector<std::string> left = {};
            bool changeLeft = false;
            for (usize index = 0; index < saved.files.size(); ++index) {
                const file &entry = saved.files[undo ? saved.files.size() - 1 - index : index];
                const contents &target = undo ? entry.before : entry.after;
                const contents &expected = undo ? entry.after : entry.before;
                const auto leave = [&](std::string what) {
                    left.push_back(std::format("'{}', which {}", entry.path, what));
                    changeLeft = changeLeft || !is_converted(entry.is);
                };
                // Making the step again beside a converted file that is an older file once more would write a newer
                // prefab than the one that file was written for. That holds wherever the file is now, and whichever
                // file stands in its place.
                const bool keepsOlder = !undo && is_converted(entry.is);
                if (const std::string moved = first ? std::string() : moved_to(*database, entry); !moved.empty()) {
                    if (keepsOlder && !names_prefabs_at(*database, moved)) {
                        return changed_since(entry.path);
                    }
                    leave(std::format("now lives at '{}'", moved));
                    continue;
                }
                CONJURE_TRY_ASSIGN(std::string onDisk, support::file_path_for(*database, entry.path));
                // Asked before the read: a write between the two shows in the bytes, and one after it in the stat.
                const core::result<core::vfs::file_stat> seen = database->vfs().stat(onDisk);
                core::result<std::vector<std::byte>> now = database->vfs().read_file(onDisk);
                if (!now.has_value()) {
                    if (first || now.get_error().generic_code() != core::error_code::NOT_FOUND) {
                        return support::io_error(
                          std::format("cannot read '{}': {}", entry.path, now.get_error().message())
                        );
                    }
                    leave("is gone");
                    continue;
                }
                if (!first && is_replaced(*database, entry, onDisk)) {
                    if (keepsOlder && !names_its_prefabs(text_of(now.value()))) {
                        return changed_since(entry.path);
                    }
                    leave("another file replaced");
                    continue;
                }
                const u64 digest = core::hash::fnv1a64(std::span<const std::byte>(now.value()));
                // A Save of the person wrote the open scene's file since the step: the file is theirs now. History
                // leaves it alone without a word, and never writes the step's record of it over it.
                if (!first && context.saved_by_person(entry.path, digest, now.value().size())) {
                    continue;
                }
                if (digest == target.digest && now.value().size() == target.bytes) {
                    continue;   // it holds already what the run would write
                }
                if (digest != expected.digest || now.value().size() != expected.bytes) {
                    if (first) {
                        return changed_since(entry.path);
                    }
                    if (keepsOlder && !names_its_prefabs(text_of(now.value()))) {
                        return changed_since(entry.path);
                    }
                    leave("another program changed");
                    continue;
                }
                CONJURE_TRY_ASSIGN(std::string becomes, read_side(context, target, entry.path));
                if (!seen.has_value()) {
                    return support::io_error(
                      std::format("cannot read '{}': {}", entry.path, seen.get_error().message())
                    );
                }
                write planned = {};
                planned.entry = &entry;
                planned.onDisk = std::move(onDisk);
                planned.was = text_of(now.value());
                planned.becomes = std::move(becomes);
                planned.size = seen.value().size;
                planned.writeTime = seen.value().writeTimeNanoseconds;
                writes.push_back(std::move(planned));
            }
            if (changeLeft) {
                // The files of the change go together, and the open scene's text fits the prefab as it is in them.
                for (const write &item : writes) {
                    if (!is_converted(item.entry->is)) {
                        left.push_back(std::format("'{}', which belongs to the same change", item.entry->path));
                    }
                }
                std::erase_if(writes, [](const write &item) {
                    return !is_converted(item.entry->is);
                });
            }
            for (const write &item : writes) {
                // Asked before the first write, and by the editor itself: one system replaces a file that may not be
                // written, another refuses.
                CONJURE_TRY(support::require_writable(context, item.entry->path));
                if (is_read_only_file(database->vfs(), item.onDisk)) {
                    return support::io_error(std::format("cannot write '{}': it is read-only", item.entry->path));
                }
            }
            // The scene's text goes where the files of the change go, and only if it is not there already: a run
            // that left them alone has left it too.
            const bool textGoes = textChanges && !changeLeft && saved.rowsStand == undo;

            bool imported = false;
            const auto fail = [&](core::error failure) -> core::result<void> {
                const std::vector<assets::asset_id> touched = written_ids(writes);
                const bool whole = write_back(context, *database, writes);
                if (imported) {
                    // What was imported meanwhile is imported again from the files as they were.
                    const core::result<void> again = import_written(context, *database, touched);
                    if (!again.has_value()) {
                        CONJURE_LOG_ERROR(LOG_EDITOR, "{}: {}", saved.label, again.get_error().message());
                    }
                }
                support::tell_history(invocation, whole);
                return failure;
            };
            for (write &item : writes) {
                // The file was read a while ago: other files were read and written since. One that another program
                // wrote meanwhile is not written over, and what this run wrote so far is taken back.
                const core::result<core::vfs::file_stat> still = database->vfs().stat(item.onDisk);
                if (first && item.entry->is == role::APPLIED &&
                    (!moved_to(*database, *item.entry).empty() || is_replaced(*database, *item.entry, item.onDisk))) {
                    return fail(changed_since(item.entry->path));
                }
                if (!still.has_value() || still.value().size != item.size ||
                    still.value().writeTimeNanoseconds != item.writeTime) {
                    return fail(changed_since(item.entry->path));
                }
                const core::result<void> written =
                  database->vfs().write_file_atomic(item.onDisk, bytes_of(item.becomes));
                if (!written.has_value()) {
                    return fail(support::io_error(
                      std::format("cannot write '{}': {}", item.entry->path, written.get_error().message())
                    ));
                }
                item.written = true;
                support::note_asset_write(context, item.entry->path, bytes_of(item.becomes));
                tell_autosave(context, item, false);
            }
            imported = true;
            const std::vector<assets::asset_id> ids = written_ids(writes);
            if (const core::result<void> done = import_written(context, *database, ids); !done.has_value()) {
                return fail(done.get_error());
            }
            if (rejoin) {
                if (const auto joined = rejoin(); !joined.has_value()) {
                    return fail(joined.get_error());
                }
            }
            if (textGoes) {
                read_shown(context, ids);
                await_prefabs(context);
                const core::json::document rows = undo ? support::turned_rows(saved.rows.root())
                                                       : core::json::document::from_value(saved.rows.root());
                // The files are today's: the text is joined with the prefabs as they are published now.
                const core::result<void> brought = support::bring_scene_rows(
                  context, rows.root(), saved.label, links, support::text_versions::TODAY
                );
                if (!brought.has_value()) {
                    const core::result<void> failed = fail(brought.get_error());
                    // The prefabs are the ones of before again, and the scene never left its text.
                    await_prefabs(context);
                    return failed;
                }
                saved.rowsStand = !undo;
                context.set_scene_dirty(true);
            }
            if (first && !context.play().is_editing()) {
                // Nothing follows in a running game: the copies of a prefab this step wrote show the one of
                // before from here on, and an Apply on one of them is refused.
                for (const file &entry : saved.files) {
                    if (entry.is == role::APPLIED && !entry.id.is_null()) {
                        context.prefab_following().note_written(entry.id);
                    }
                }
            }
            if (first && saved.waitsForStop) {
                // The file has what the rows say, and no scene has it yet: the saved scene and the prefab's file
                // would not fit together if the editor closed now, without a Stop. So the scene counts as changed
                // from here on, and closing asks. Stop puts the mark back, and the settle sets it again.
                context.set_scene_dirty(true);
            }
            if (!left.empty()) {
                warn_left(saved, undo, left, textChanges && changeLeft && saved.rowsStand == undo);
            }

            // Until the scene is saved its file and the prefab's do not fit together: the question about unsaved
            // changes says so, and the recovery copy is written now and not at its next turn.
            const std::shared_ptr<const scene::scene_text> kept = context.kept_scene_text();
            const bool follows = kept != nullptr && kept->file.version == scene::NESTED_FORMAT_VERSION;
            for (const write &item : writes) {
                if (!follows) {
                    break;      // a scene that holds its copies whole has all of them in its own file
                }
                const contents &target = undo ? item.entry->before : item.entry->after;
                const contents &expected = undo ? item.entry->after : item.entry->before;
                const bool carries = item.entry->is == role::APPLIED || item.entry->is == role::GENERATED_PREFAB;
                std::vector<std::pair<std::string, std::string>> parts = {};
                for (const handed_part &part : saved.handed) {
                    if (carries) {
                        parts.emplace_back(part.part, part.prefab);
                    }
                }
                context.note_step_file(item.entry->path, expected.digest, target.digest, undo, parts);
            }
            if (context.has_scene() && context.scene_dirty() && context.play().is_editing()) {
                if (scene_autosave *autosave = scene_autosave::get(context); autosave != nullptr) {
                    autosave->tick(context, true);
                }
            }
            return core::result<void>::success();
        }

        /// <summary>
        /// run_files, and History hears whether a run that failed left everything as it was: it keeps such a step
        /// for another try.
        /// </summary>
        [[nodiscard]] core::result<void> run(
          command_invocation &invocation,
          history &saved,
          bool undo,
          bool first,
          std::shared_ptr<entity_links> *links,
          const draft_rejoin &rejoin = {}
        ) {
            core::result<void> done = run_files(invocation, saved, undo, first, links, rejoin);
            if (!done.has_value() && !invocation.errorDetails.root()["unchanged"].is_valid()) {
                support::tell_history(invocation, true);    // it failed before its first write
            }
            return done;
        }

        /// <summary>
        /// The size of the record that holds 'saved', with its converted files or without them.
        /// </summary>
        [[nodiscard]] undo_size size_of(const history &saved, bool converted) {
            undo_size size = {};
            size.memory = sizeof(history) + saved.label.capacity() + saved.rowsBytes;
            u64 texts = 0;
            for (const file &entry : saved.files) {
                if (!converted && is_converted(entry.is)) {
                    continue;
                }
                size.memory += sizeof(file) + entry.path.capacity();
                texts += entry.before.bytes + entry.after.bytes;
            }
            for (const handed_part &part : saved.handed) {
                size.memory += sizeof(handed_part) + part.part.capacity() + part.prefab.capacity();
            }
            if (texts > undo_payload_store::INLINE_LIMIT) {
                size.disk = texts;
            } else {
                size.memory += static_cast<usize>(texts);
            }
            return size;
        }

        /// <summary>
        /// Moves the contents the record holds into the undo folder.
        /// </summary>
        [[nodiscard]] core::result<void> store_sides(editor_context &context, history &saved) {
            undo_payload_store &store = context.undo_payloads();
            for (file &entry : saved.files) {
                for (contents *side : {&entry.before, &entry.after}) {
                    std::shared_ptr<undo_payload> kept = store.reserve(undo_payload_use::COPY, entry.path);
                    const core::result<void> stored = store.store(*kept, bytes_of(side->text));
                    if (!stored.has_value()) {
                        kept->expire();
                        return stored.get_error();
                    }
                    side->stored = std::move(kept);
                }
            }
            return core::result<void>::success();
        }

        /// <summary>
        /// Frees the memory of a text the undo folder has. Assigning an empty string would keep it with libstdc++.
        /// </summary>
        void let_go(std::string &text) noexcept {
            std::string().swap(text);
        }

        void expire_sides(history &saved) {
            for (file &entry : saved.files) {
                for (contents *side : {&entry.before, &entry.after}) {
                    if (side->stored != nullptr) {
                        side->stored->expire();
                        side->stored.reset();
                    }
                }
            }
        }

    }   // namespace

    core::result<void> import_files(editor_context &context, std::span<const assets::asset_id> ids) {
        assets::asset_database *database = context.asset_database();
        if (database == nullptr) {
            return support::not_available("the asset database is not available (cooked project or no project)");
        }
        return import_written(context, *database, ids);
    }

    void wait_for_prefabs(editor_context &context) {
        await_prefabs(context);
    }

    contents contents_of(std::string text) {
        contents made = {};
        made.digest = core::hash::fnv1a64(bytes_of(text));
        made.bytes = text.size();
        made.text = std::move(text);
        return made;
    }

    usize history::memory() const noexcept {
        usize total = sizeof(history) + label.capacity() + rowsBytes;
        total += files.capacity() * sizeof(file);
        for (const file &entry : files) {
            total += entry.path.capacity() + entry.before.text.capacity() + entry.after.text.capacity();
        }
        total += handed.capacity() * sizeof(handed_part);
        for (const handed_part &part : handed) {
            total += part.part.capacity() + part.prefab.capacity();
        }
        total += left.capacity() * sizeof(std::string);
        for (const std::string &name : left) {
            total += name.capacity();
        }
        return total;
    }

    core::result<inside_step> convert_inside(
      command_invocation &invocation,
      std::vector<file> files,
      std::string label
    ) {
        editor_context &context = invocation.context;
        inside_step step = {};
        step.ran = std::make_shared<history>();
        history &saved = *step.ran;
        saved.files = std::move(files);
        saved.label = std::move(label);
        saved.sceneGeneration = context.scene_generation();
        saved.rowsBytes = saved.rows.to_string().size();
        // Asked before the first write, as execute() asks: whether undo has room for the files as they were.
        const undo_size size = size_of(saved, true);
        step.kept = !invocation.takingBack && context.undo().fits(size);
        if (step.kept && size.disk != 0 && !store_sides(context, saved).has_value()) {
            expire_sides(saved);
            step.kept = false;
        }
        const core::result<void> done = run(invocation, saved, false, true, nullptr);
        if (!done.has_value()) {
            expire_sides(saved);
            return done.get_error();
        }
        saved.rowsStand = true;
        if (!step.kept && !invocation.takingBack) {
            CONJURE_LOG_WARN(
              LOG_EDITOR,
              "{}: undo has no room for the {} older file(s) it converted, so Undo leaves them converted. Earlier "
              "undo steps on those files no longer work.",
              saved.label,
              saved.files.size()
            );
        }
        return step;
    }

    void keep_inside(inside_step &step, command_inverse *inverse) {
        if (step.ran == nullptr) {
            return;
        }
        if (!step.kept || inverse == nullptr || inverse->fileEdit == nullptr) {
            expire_sides(*step.ran);
            step.ran.reset();
            return;
        }
        for (file &entry : step.ran->files) {
            for (contents *side : {&entry.before, &entry.after}) {
                if (side->stored != nullptr) {
                    let_go(side->text);
                    inverse->payloads.push_back(side->stored);
                }
            }
        }
        hold_files(*inverse, std::move(step.ran));
    }

    void take_back_inside(command_invocation &invocation, inside_step &step) {
        if (step.ran == nullptr) {
            return;
        }
        const core::result<void> back = run(invocation, *step.ran, true, false, nullptr);
        if (!back.has_value()) {
            CONJURE_LOG_WARN(
              LOG_EDITOR,
              "{}: the older files it converted stay converted. They look as before. {}",
              step.ran->label,
              back.get_error().message()
            );
        }
        expire_sides(*step.ran);
        step.ran.reset();
    }

    core::result<command_outcome> execute(
      command_invocation &invocation,
      command_outcome outcome,
      std::shared_ptr<history> saved,
      const draft_rejoin &rejoin
    ) {
        editor_context &context = invocation.context;
        if (outcome.label.empty()) {
            outcome.label = saved->label;
        }
        saved->label = outcome.label;
        saved->sceneGeneration = context.scene_generation();

        // Seal an edited model before the history budget and disk checks. Every replay, including
        // Stop after Apply in Play, uses these exact bytes without rebasing against a later export.
        for (auto &entry : saved->files) {
            if (entry.is == role::APPLIED) {
                CONJURE_TRY(model_base::record_edit(context, entry.id, entry.before.text, entry.after.text));
                entry.after = contents_of(std::move(entry.after.text));
            }
        }
        saved->rowsBytes = saved->rows.to_string().size();
        saved->waitsForStop = !context.play().is_editing() && saved->rows.root().size() != 0;

        // Asked before the first write: whether undo has room for the step. The whole step is run in any case.
        std::optional<history> whole = std::nullopt;
        undo_keeping keeping = undo_keeping::RECORDED;
        const bool recorded = !invocation.takingBack;
        if (recorded) {
            if (!context.undo().fits(size_of(*saved, true)) && has_converted(*saved) &&
                context.undo().fits(size_of(*saved, false))) {
                // The record holds the changed prefab and the scene's text. The converted files stay converted: they
                // look as before, and follow the prefab from now on.
                whole = *saved;
                for (const file &entry : whole->files) {
                    if (is_converted(entry.is)) {
                        saved->left.push_back(entry.path);
                    }
                }
                std::erase_if(saved->files, [](const file &entry) {
                    return is_converted(entry.is);
                });
            }
            const undo_size size = size_of(*saved, true);
            CONJURE_TRY_ASSIGN(keeping, context.dispatcher().reserve_undo(invocation, outcome.label, size));
            if (keeping == undo_keeping::RECORDED && size.disk != 0) {
                const core::result<void> stored = store_sides(context, *saved);
                if (!stored.has_value()) {
                    expire_sides(*saved);
                    CONJURE_TRY_ASSIGN(
                      keeping,
                      context.dispatcher().refuse_undo_files(
                        invocation, outcome.label, size.disk, stored.get_error().message()
                      )
                    );
                }
            }
        }

        std::shared_ptr<entity_links> links = {};
        const core::result<void> done = run(
          invocation, whole.has_value() ? *whole : *saved, false, true, &links, rejoin
        );
        if (!done.has_value()) {
            expire_sides(*saved);
            return done.get_error();
        }
        saved->rowsStand = !saved->waitsForStop;
        // What led to an entity the step took away leads to the one in its place, and to it again after an Undo.
        support::restore_links(context, links, false);
        support::repair_links(context);
        if (!recorded || keeping == undo_keeping::UNRECORDED) {
            expire_sides(*saved);
            if (keeping == undo_keeping::UNRECORDED) {
                outcome.inverse.reset();
                outcome.replay.reset();
                outcome.unrecorded = true;
                outcome.unrecordedReason = invocation.unrecordedReason;
            }
            return outcome;
        }
        if (!saved->left.empty()) {
            CONJURE_LOG_WARN(
              LOG_EDITOR,
              "{}: undo has no room for the {} older file(s) it converted, so Undo leaves them converted. Earlier "
              "undo steps on those files no longer work.",
              saved->label,
              saved->left.size()
            );
            core::json::document left = core::json::document::array();
            for (const std::string &path : saved->left) {
                left.push_back(path);
            }
            outcome.result.set("leftConverted", left);
        }
        outcome.inverse = command_inverse{"prefab.restore_files", core::json::document::object()};
        outcome.inverse->links = std::move(links);
        outcome.replay = command_request{"prefab.restore_files", core::json::document::object()};
        for (file &entry : saved->files) {
            for (contents *side : {&entry.before, &entry.after}) {
                if (side->stored != nullptr) {
                    let_go(side->text);
                    outcome.inverse->payloads.push_back(side->stored);
                }
            }
        }
        keep_files(*outcome.inverse, saved);
        return outcome;
    }

    bool waits_for_stop(const command_inverse &inverse) noexcept {
        const history *saved = kept_files(inverse.fileEdit.get());
        return saved != nullptr && saved->waitsForStop;
    }

    void settle_after_play(editor_context &context, std::span<command_inverse> kept, bool sceneStays) {
        bool brought = false;
        for (command_inverse &inverse : kept) {
            history *saved = kept_files(inverse.fileEdit.get());
            if (saved == nullptr || !saved->waitsForStop) {
                continue;
            }
            // Whatever comes of it, the step is one over its files from here on, and over the rows that fit.
            saved->waitsForStop = false;
            const core::json::document played = std::exchange(saved->rows, core::json::document::array());
            saved->rowsBytes = saved->rows.to_string().size();
            saved->rowsStand = false;
            if (!sceneStays || !support::steps_go_by_text(context)) {
                continue;
            }
            saved->sceneGeneration = context.scene_generation();
            // The scene is joined with the prefabs as they are published now, so the ones the step wrote are read.
            std::vector<assets::asset_id> written = {};
            for (const file &entry : saved->files) {
                if (!entry.id.is_null() && entry.is != role::CONVERTED_SCENE) {
                    written.push_back(entry.id);
                }
            }
            read_shown(context, written);
            await_prefabs(context);
            std::shared_ptr<entity_links> links = {};
            support::play_fit found = {};
            core::result<core::json::document> rows = support::rows_after_play(context, played.root(), found);
            core::result<void> done = core::result<void>::success();
            if (!rows.has_value()) {
                done = rows.get_error();
            } else if (rows->root().size() != 0) {
                done = support::bring_scene_rows(
                  context, rows->root(), saved->label, &links, support::text_versions::TODAY
                );
            }
            if (!done.has_value()) {
                CONJURE_LOG_ERROR(
                  LOG_EDITOR,
                  "{}: the scene of before Play could not take what was applied while playing ({}). Its copy shows "
                  "the prefab as the file has it now, beside what the copy had itself. Undo takes the file back.",
                  saved->label,
                  done.get_error().message()
                );
                continue;
            }
            if (found.lost != 0) {
                CONJURE_LOG_WARN(
                  LOG_EDITOR,
                  "{}: the prefab no longer has {} part(s) it took while playing, so they stay parts of this scene. "
                  "Its file was changed after the Apply.",
                  saved->label,
                  found.lost
                );
            }
            // The question about unsaved changes names the parts this scene handed over, and no others.
            const std::set<core::uuid> handed(found.handed.begin(), found.handed.end());
            std::erase_if(saved->handed, [&](const handed_part &part) {
                return !handed.contains(part.guid);
            });
            for (const file &entry : saved->files) {
                if (entry.is == role::APPLIED || entry.is == role::GENERATED_PREFAB) {
                    std::vector<std::pair<std::string, std::string>> parts = {};
                    for (const handed_part &part : saved->handed) {
                        parts.emplace_back(part.part, part.prefab);
                    }
                    context.note_step_file(entry.path, entry.before.digest, entry.after.digest, false, parts);
                }
            }
            if (rows->root().size() == 0) {
                continue;
            }
            saved->rows = std::move(rows).value();
            saved->rowsBytes = saved->rows.to_string().size();
            saved->rowsStand = true;
            support::restore_links(context, links, false);
            support::repair_links(context);
            inverse.links = std::move(links);
            context.set_scene_dirty(true);
            brought = true;
        }
        if (brought) {
            if (scene_autosave *autosave = scene_autosave::get(context); autosave != nullptr) {
                autosave->tick(context, true);
            }
        }
    }

    core::result<command_outcome> replay(command_invocation &invocation, history &saved, bool undo) {
        CONJURE_TRY(run(invocation, saved, undo, false, nullptr));
        command_outcome outcome = {};
        outcome.skipRecording = true;
        return outcome;
    }

}   // namespace conjure::editor::filing
