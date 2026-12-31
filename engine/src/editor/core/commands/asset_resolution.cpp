#include "editor/core/commands/asset_resolution.h"

#include "editor/core/commands/command_support.h"
#include "editor/core/undo_payload_store.h"
#include "conjure/editor/background_imports.h"
#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/undo_stack.h"

#include "conjure/core/log.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/engine/project.h"
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "conjure/scripting/script_runtime.h"
#endif

#include <format>
#include <utility>

namespace conjure::editor::resolving {

    namespace {

        [[nodiscard]] core::result<void> check_editor(const command_invocation &invocation) {
            auto &context = invocation.context;
            auto *database = context.asset_database();
            if (!context.play().is_editing()) {
                return support::invalid_args("Stop Play before resolving references.");
            }
            if (!context.project() || !database || database->vfs().is_read_only() ||
                !dynamic_cast<const core::vfs::native_file_system *>(&database->vfs())) {
                return support::invalid_args("Open a writable project first.");
            }
            if (context.imports().running() || database->has_open_batch() ||
                database->deferred_imports().remaining != 0) {
                return core::make_error(protocol_error_code::BUSY, "Wait for imports to finish.");
            }
            if (context.dispatcher().in_batch() ||
                !support::require_no_transaction(invocation, "Resolve references").has_value()) {
                return support::invalid_args("Resolve references outside a batch or a transaction.");
            }
            return core::status::success();
        }

        void release_removed(editor_context &context, const history &saved) {
            if (context.assets() != nullptr) {
                for (const auto &id : saved.ids) {
                    if (!context.asset_database()->find(id)) {
                        context.assets_of_scene().give_up(id);
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
                        if (auto *scripts = context.scripting(); scripts != nullptr && scripts->give_up.is_bound()) {
                            scripts->give_up(id);
                        }
#endif
                        context.assets()->cancel_load(id);
                    }
                }
            }
        }

    }   // namespace

    usize history::memory() const noexcept {
        usize total = sizeof(history) + scene.capacity() + folder.capacity();
        total += textBefore.capacity() + textAfter.capacity() + rowsBytes;
        total += targets.capacity() * sizeof(replacement_target);
        for (const auto &target : targets) {
            total += target.path.capacity();
        }
        total += ids.capacity() * sizeof(assets::asset_id);
        total += documents.capacity() * sizeof(moving::replacement) + live.capacity() * sizeof(component_change);
        total += (relocations.capacity() + transfers.capacity()) * sizeof(std::pair<std::string, std::string>);
        total += parked.capacity() * sizeof(parking);
        for (const auto &record : records) {
            total += record.memory();
        }
        for (const auto &doc : documents) {
            total += doc.name.capacity() + doc.before.capacity() + doc.after.capacity();
        }
        for (const auto &change : live) {
            total += change.type.capacity() + change.before.capacity() + change.after.capacity();
        }
        for (const auto *paths : {&relocations, &transfers}) {
            for (const auto &[from, to] : *paths) {
                total += from.capacity() + to.capacity();
            }
        }
        for (const auto &path : parked) {
            total += path.name.capacity();
        }
        for (const auto *paths : {&names, &absent, &inherited}) {
            for (const auto &path : *paths) {
                total += sizeof(std::string) + 4 * sizeof(void *) + path.capacity();
            }
        }
        for (const auto &[name, stamp] : contents) {
            total += sizeof(decltype(contents)::value_type) + 4 * sizeof(void *) + name.capacity() + stamp.capacity();
        }
        for (const auto &[name, state] : states) {
            total += sizeof(decltype(states)::value_type) + 4 * sizeof(void *) + name.capacity();
        }
        for (const auto &[name, digest] : uses) {
            total += sizeof(decltype(uses)::value_type) + 4 * sizeof(void *) + name.capacity();
        }
        return total;
    }

    core::result<command_outcome> execute(command_invocation &invocation, command_outcome outcome, plan &work) {
        auto &context = invocation.context;
        CONJURE_TRY(check_editor(invocation));
        if (!work.ready || !invocation.args.contains("expected")) {
            return support::invalid_args("Check the files and choose what to do with each reference first.");
        }
        auto saved = std::make_shared<history>();
        saved->root = work.moves.root;
        CONJURE_TRY(collect_edits(context, work, *saved));
        CONJURE_TRY(prepare_files(context, work, *saved));
        const auto path = saved->folder.empty() ? *saved->names.begin() : saved->folder;
        const auto *command = saved->folder.empty() ? "asset.delete" : "asset.delete_folder";
        auto args = core::json::object({{saved->folder.empty() ? "asset" : "path", path}});
        saved->slot = context.undo_payloads().reserve(undo_payload_use::UNDO, path);
        outcome.label = std::format("Resolve references in '{}'", path);
        outcome.skipRecording = false;
        outcome.inverse = command_inverse{command, args};
        outcome.replay = command_request{command, args};
        outcome.inverse->payloads.push_back(saved->slot);
        keep_resolution(*outcome.inverse, saved);
        auto size = undo_stack::size_of(outcome.label, *outcome.replay, *outcome.inverse);
        size.disk = saved->bytes;
        CONJURE_TRY_ASSIGN(const auto keeping, context.dispatcher().reserve_undo(invocation, outcome.label, size));
        CONJURE_TRY(exchange(invocation, *saved, false, true, false));
        std::shared_ptr<entity_links> links = {};
        if (const auto brought = bring_text(context, *saved, &links); !brought.has_value()) {
            // The files are in place, and the open scene could not go along: the step is taken back.
            CONJURE_TRY(exchange(invocation, *saved, true, false, false));
            return brought.get_error();
        }
        // What led to an entity the step took away leads to the one in its place, and to it again after an Undo.
        support::restore_links(context, links, false);
        support::repair_links(context);
        outcome.inverse->links = std::move(links);
        if (saved->closeScene) {
            // Close only after the journal has retired. A failed write must leave the open scene alone.
            command_request close = {};
            close.name = "scene.close";
            close.args = core::json::object({{"discard", true}});
            close.clientId = invocation.clientId;
            const auto closed = context.dispatcher().execute(close);
            if (!closed.has_value()) {
                CONJURE_TRY(exchange(invocation, *saved, true, false, false));
                return closed.get_error();
            }
        }
        release_removed(context, *saved);
        outcome.result.set("closedScene", saved->closeScene);
        outcome.result.set("retained", work.retained.size() > work.moves.paths.size());
        outcome.result.set("permanent", keeping == undo_keeping::UNRECORDED);
        if (keeping == undo_keeping::UNRECORDED) {
            saved->slot->expire();
            outcome.inverse.reset();
            outcome.replay.reset();
            outcome.unrecorded = true;
            outcome.unrecordedReason = invocation.unrecordedReason;
        }
        return outcome;
    }

    core::result<command_outcome> replay(command_invocation &invocation, const history &saved) {
        support::tell_history(invocation, true);
        CONJURE_TRY(check_editor(invocation));
        CONJURE_TRY(check_rows(invocation.context, saved));
        CONJURE_TRY(exchange(invocation, saved, invocation.files.undo, false, false));
        if (const auto brought = bring_rows(invocation.context, saved, invocation.files.undo); !brought.has_value()) {
            // The files went, and the open scene could not go along: they go back, so the step can be tried again.
            const auto back = exchange(invocation, saved, !invocation.files.undo, false, true);
            if (!back.has_value()) {
                support::tell_history(invocation, false);
                CONJURE_LOG_ERROR(LOG_EDITOR, "The files of the step could not be put back: {}",
                  back.get_error().message());
            }
            return brought.get_error();
        }
        if (!invocation.files.undo) {
            release_removed(invocation.context, saved);
        }
        command_outcome outcome = {};
        outcome.skipRecording = true;
        return outcome;
    }

}   // namespace conjure::editor::resolving
