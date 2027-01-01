#include "conjure/editor/command_dispatcher.h"

#include "editor/core/commands/command_support.h"
#include "editor/core/prefab_view.h"
#include "editor/core/undo_payload_store.h"

#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/log_category.h"

#include "conjure/core/assert.h"
#include "conjure/core/string_utils.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <limits>
#include <optional>
#include <string_view>
#include <utility>

namespace conjure::editor {

    namespace {
        [[nodiscard]] bool prefab_navigation(std::string_view name) {
            return name == "prefab.open" || name == "prefab.save" || name == "prefab.close";
        }

        // How much of an unknown command's name an error message echoes; real names are far shorter.
        constexpr usize MAX_ECHOED_NAME_BYTES = 128;

        // One private argument per command. Only recorded history may supply it, never a client.
        constexpr std::array<std::pair<std::string_view, std::string_view>, 3> HISTORY_KEYS = {{
          {"component.add", "prefabOwner"},
          {"component.remove", "removedPrefabOwner"},
          {"entity.set_parent", "departedParts"},
        }};

        // Only these editor-local actions and reads can finish without recording a lasting change.
        // In particular, a screenshot can write a file and is not a camera or display adjustment.
        [[nodiscard]] bool transient_batch_child(std::string_view command, command_flags flags) {
            return has_flag(flags, command_flags::READ_ONLY) || command == "selection.set" ||
              command == "selection.clear" || command == "selection.box" || command == "view.set_camera" ||
              command == "view.focus" || command == "view.set_mode" || command == "view.set_debug_view" ||
              command == "view.debug_draw";
        }

        /// <summary>
        /// Whether a refused command of an undo or redo step left everything as it was. The commands that write files
        /// say so (support::tell_history). Any other is believed after a part of the step was taken back ('halfway');
        /// one that is refused at once would only be refused again. A batch reports its own rollback separately
        /// from the details of the child that failed.
        /// </summary>
        [[nodiscard]] bool changed_nothing(
          const protocol_request &request,
          const protocol_response &response,
          bool halfway
        ) {
            if (request.command == "editor.batch") {
                return response.errorDetails.root()["batchUnchanged"].as_bool();
            }
            const core::json::value unchanged = response.errorDetails.root()["unchanged"];
            const bool mayBeHalfDone = request.command == "asset.restore" || request.command == "prefab.apply";
            if (unchanged.is_valid()) {
                return unchanged.as_bool();
            }
            return halfway && !mayBeHalfDone;
        }

        /// <summary>
        /// Lets go of the files of a change that was taken back for good: nobody can redo it, and the project has the
        /// contents of a copy again.
        /// </summary>
        void release_files_of(const command_inverse &inverse) noexcept {
            for (const std::shared_ptr<undo_payload> &payload : inverse.payloads) {
                if (payload->use() == undo_payload_use::REDO) {
                    payload->expire();
                } else if (payload->use() == undo_payload_use::COPY) {
                    payload->discard();
                }
            }
        }

        /// <summary>
        /// Appends the guid a value names when it is a guid string.
        /// </summary>
        void append_guid(const core::json::value &value, std::vector<core::uuid> &out) {
            if (!value.is_string()) {
                return;
            }
            const std::optional<core::uuid> guid = core::uuid::parse(value.as_string());
            if (guid.has_value() && !guid->is_null()) {
                out.push_back(*guid);
            }
        }

        /// <summary>
        /// The name as an error message quotes it: whole when short, otherwise its first MAX_ECHOED_NAME_BYTES
        /// bytes cut back to a code point boundary (a split character would make the response invalid UTF-8,
        /// which the JSON writer refuses) followed by "...".
        /// </summary>
        [[nodiscard]] std::string echoed_name(std::string_view name) {
            if (name.size() <= MAX_ECHOED_NAME_BYTES) {
                return std::string(name);
            }
            usize cut = MAX_ECHOED_NAME_BYTES;
            while (cut > 0 && (static_cast<unsigned char>(name[cut]) & 0xC0u) == 0x80u) {
                --cut;
            }
            return std::string(name.substr(0, cut)) + "...";
        }

        /// <summary>
        /// Commands that act on the open scene without the flags of a scene edit.
        /// </summary>
        constexpr std::array<std::string_view, 5> SCENE_COMMANDS = {
            "history.undo", "history.redo", "history.clear", "scene.close", "play.start",
        };

        /// <summary>
        /// The selected entities, the primary last.
        /// </summary>
        [[nodiscard]] std::vector<core::uuid> selection_of(editor_context &context) {
            const std::span<const core::uuid> selected = context.selection().guids();
            std::vector<core::uuid> guids(selected.begin(), selected.end());
            const core::uuid primary = context.selection().primary();
            if (!primary.is_null()) {
                guids.push_back(primary);
            }
            return guids;
        }

        [[nodiscard]] bool is_scene_command(
          const command_descriptor &descriptor,
          const core::json::value &args
        ) noexcept {
            // Only prefab.create from an entity acts on the scene. A held request must not capture a
            // same-named entity from a scene opened during imports.
            if (descriptor.name == "prefab.create") {
                return args.contains("entity");
            }
            const bool isEdit = has_flag(descriptor.flags, command_flags::MUTATES) &&
              has_flag(descriptor.flags, command_flags::REQUIRES_SCENE);
            return isEdit ||
              std::find(SCENE_COMMANDS.begin(), SCENE_COMMANDS.end(), descriptor.name) != SCENE_COMMANDS.end();
        }
    }

    /// <summary>
    /// 'limit' names what is passed: "size", which a higher size limit helps; "memory", the fixed ceiling; "copy",
    /// files the undo folder did not take.
    /// </summary>
    struct command_dispatcher::undo_excess {
        std::string_view limit = "";
        u64 neededBytes = 0;
        u64 limitBytes = 0;
        std::string reason = "";
    };

    /// <summary>
    /// Why a command of an undo or redo step failed; no 'cause' when it did not. 'unchanged' while everything is as it
    /// was before the step.
    /// </summary>
    struct command_dispatcher::step_failure {
        std::optional<core::error> cause = std::nullopt;
        bool unchanged = false;
    };

    command_dispatcher::command_dispatcher(editor_context &context, command_registry &registry, undo_stack &undo) :
        mContext(&context),
        mRegistry(&registry),
        mUndo(&undo) {
        mUndo->mContext = &context;
    }

    command_dispatcher::~command_dispatcher() {
        mUndo->mContext = nullptr;
    }

    std::optional<protocol_response> command_dispatcher::dispatch(const protocol_request &request) {
        // Route once, before taking a history or event scope. The document owns the whole batch.
        // Navigation itself must run outside that scope, since it can replace the foreground.
        if (request.document != 0 && !mContext->editing_prefab() && !prefab_navigation(request.command)) {
            auto *front = mContext->viewed_prefab();
            if (front && front->token == request.document) {
                const prefab_target target(*mContext, front->address(), true);
                if (target) {
                    return front->commands.dispatch(request);
                }
            }
        }
        const editor_context::editing_work work(*mContext);
        const undo_move_scope moving(mContext->undo_payloads());
        std::optional<protocol_response> response = dispatch_internal(request);
        if (response.has_value()) {
            response->clientId = request.clientId;
            offer_unrecorded(request, *response);
        }
        record(request, response);
        // Every subscribed client hears this event, an inspect-only one among them, and the name of an unknown
        // command is whatever its sender typed: a token must not travel in it.
        const protocol_server *server = mContext->server();
        const bool nameHoldsToken = server != nullptr && server->contains_token(request.command);
        mContext->events().emit(
          editor_event::COMMAND_EXECUTED,
          core::json::object({
            {"clientId", request.clientId},
            {"cmd", nameHoldsToken ? audit_log::TOKEN_MARK : std::string_view(request.command)},
            {"ok", response.has_value() ? response->ok : true},
            {"async", !response.has_value()},
          })
        );
        return response;
    }

    void command_dispatcher::record(
      const protocol_request &request,
      const std::optional<protocol_response> &response
    ) const {
        if (!response.has_value()) {
            return;   // Linked to its pending ticket when the handler returned.
        }
        if (!request.waited) {
            audit(request, response, false);
            return;
        }
        finish_audit(request.auditId, response->errorCode);
        if (!response->ok) {
            // Also say why in the editor log. The client may have left.
            CONJURE_LOG_WARN(
              LOG_EDITOR,
              "{} of client {} waited for {} and was then refused: {}",
              request.command,
              request.clientId,
              request.command == "editor.quit" || request.command == "project.open" ||
                request.command == "project.close" ? "an export" : "the imports",
              response->errorMessage
            );
        }
    }

    void command_dispatcher::refuse(
      const protocol_request &request,
      protocol_error_code code,
      std::string_view message
    ) {
        protocol_response refused = make_error_response(
          request.id.root(),
          code,
          std::format("'{}' was not carried out: {}", request.command, message)
        );
        refused.clientId = request.clientId;
        record(request, refused);
        mCompleted.push_back(std::move(refused));
    }

    core::result<core::json::document> command_dispatcher::execute(const command_request &request) {
        protocol_request wrapped = {};
        wrapped.command = request.name;
        wrapped.args = request.args;
        wrapped.clientId = request.clientId;
        wrapped.coalesceKey = request.coalesceKey;
        wrapped.allowUnrecorded = request.allowUnrecorded;
        std::optional<protocol_response> response = dispatch(wrapped);
        if (!response.has_value()) {
            return core::json::document::object();
        }
        if (!response->ok) {
            return core::make_error(response->errorCode, response->errorMessage);
        }
        return std::move(response->result);
    }

    void command_dispatcher::extend_deadlines(f64 seconds) noexcept {
        if (!(seconds > 0.0)) {
            return;
        }
        for (pending_request &pending : mPending) {
            pending.deadlineSeconds += seconds;
        }
    }

    void command_dispatcher::exempt_from_timeout(u64 ticket) noexcept {
        for (pending_request &pending : mPending) {
            if (pending.ticket == ticket) {
                pending.deadlineSeconds = std::numeric_limits<f64>::infinity();
            }
        }
    }

    bool command_dispatcher::has_request_without_timeout(u32 clientId) const noexcept {
        return std::any_of(mPending.begin(), mPending.end(), [clientId](const pending_request &pending) {
            return pending.clientId == clientId && std::isinf(pending.deadlineSeconds);
        });
    }

    void command_dispatcher::resolve_completed(std::vector<protocol_response> &outResponses) {
        const f64 now = now_seconds();
        for (usize index = 0; index < mPending.size();) {
            pending_request &pending = mPending[index];
            if (now >= pending.deadlineSeconds) {
                protocol_response timedOut = make_error_response(
                  pending.id.root(),
                  protocol_error_code::TIMEOUT,
                  std::format("'{}' did not complete within {} seconds", pending.command, mAsyncTimeoutSeconds)
                );
                timedOut.clientId = pending.clientId;
                CONJURE_LOG_WARN(LOG_EDITOR, "async command '{}' timed out", pending.command);
                finish_audit(pending.auditId, timedOut.errorCode);
                mCompleted.push_back(std::move(timedOut));
                mPending.erase(mPending.begin() + static_cast<isize>(index));
                continue;
            }
            ++index;
        }
        for (protocol_response &response : mCompleted) {
            if (response.clientId == 0) {
                mOnLocalResponse.emit(response);
            }
            outResponses.push_back(std::move(response));
        }
        mCompleted.clear();
    }

    void command_dispatcher::cancel_client(u32 clientId) {
        for (usize index = 0; index < mPending.size();) {
            if (mPending[index].clientId == clientId) {
                CONJURE_LOG_INFO(
                  LOG_EDITOR,
                  "client {} disconnected: pending '{}' cancelled",
                  clientId,
                  mPending[index].command
                );
                finish_audit(mPending[index].auditId, protocol_error_code::CANCELLED);
                mPending.erase(mPending.begin() + static_cast<isize>(index));
                continue;
            }
            ++index;
        }
        std::erase_if(mCompleted, [clientId](const protocol_response &response) {
            return response.clientId == clientId;
        });
        if (mUndo->has_transaction(clientId)) {
            (void) mContext->end_transaction(clientId);
        }
    }

    void command_dispatcher::cancel_for_prefab() {
        // The task checks its ticket before touching the level. Complete now even if Back is pressed
        // before the next tick. A screenshot that already owns its pixels can still finish encoding.
        for (usize index = 0; index < mPending.size();) {
            const auto &pending = mPending[index];
            if (pending.clientId != 0 && (has_flag(pending.flags, command_flags::MUTATES) ||
              has_flag(pending.flags, command_flags::REQUIRES_SCENE) || pending.command == "editor.exec_file")) {
                complete(pending.ticket, make_error_response(
                  pending.id.root(), protocol_error_code::CANCELLED,
                  std::format("'{}' was cancelled because a prefab was opened.", pending.command)
                ));
                continue;
            }
            ++index;
        }
    }

    void command_dispatcher::cancel_all(protocol_error_code code, std::string_view message) {
        for (pending_request &pending : mPending) {
            protocol_response cancelled = make_error_response(
              pending.id.root(),
              code,
              std::format("'{}' was cancelled: {}", pending.command, message)
            );
            cancelled.clientId = pending.clientId;
            finish_audit(pending.auditId, code);
            mCompleted.push_back(std::move(cancelled));
        }
        if (!mPending.empty()) {
            CONJURE_LOG_INFO(LOG_EDITOR, "{} pending asynchronous request(s) cancelled: {}", mPending.size(), message);
        }
        mPending.clear();
    }

    usize command_dispatcher::pending_count(u32 clientId) const noexcept {
        usize count = 0;
        for (const pending_request &pending : mPending) {
            if (pending.clientId == clientId) {
                ++count;
            }
        }
        return count;
    }

    bool command_dispatcher::owes_response(u32 clientId) const noexcept {
        if (pending_count(clientId) > 0) {
            return true;
        }
        return std::any_of(mCompleted.begin(), mCompleted.end(), [clientId](const protocol_response &response) {
            return response.clientId == clientId;
        });
    }

    bool command_dispatcher::changes_scene_or_play(const protocol_request &request) const {
        const command_descriptor *descriptor = mRegistry->find(request.command);
        if (descriptor == nullptr || has_flag(descriptor->flags, command_flags::READ_ONLY)) {
            return false;
        }
        return descriptor->name == "scene.open" || descriptor->name == "scene.new" ||
               descriptor->name == "editor.exec_file" || descriptor->name.starts_with("play.") ||
               acts_on_scene(*descriptor, request.args.root());
    }

    bool command_dispatcher::has_pending_first() const noexcept {
        return std::any_of(mPending.begin(), mPending.end(), [](const pending_request &pending) {
            return pending.goesFirst;
        });
    }

    void command_dispatcher::complete(u64 ticket, protocol_response response) {
        const auto position = std::find_if(mPending.begin(), mPending.end(), [ticket](const pending_request &pending) {
            return pending.ticket == ticket;
        });
        if (position == mPending.end()) {
            CONJURE_ASSERT(false, "command_dispatcher::complete: ticket {} is not pending", ticket);
            return;
        }
        if (!response.ok && !response.asked && response.errorCode == protocol_error_code::UNDO_TOO_LARGE &&
            ticket != mDispatchingTicket) {
            // A command that asks for undo room only after it waited was refused there: the window asks its question
            // as it does for one that was refused at its dispatch.
            protocol_request request = {};
            request.id = position->id;
            request.command = position->command;
            request.args = position->args;
            request.coalesceKey = position->coalesceKey;
            request.allowUnrecorded = position->allowUnrecorded;
            request.clientId = position->clientId;
            offer_unrecorded(request, response);
        }
        if (!response.ok && !response.asked && position->clientId == 0 && ticket != mDispatchingTicket) {
            // The UI fires its commands and moves on: without this line a parked UI request that fails later, a
            // prefab.instantiate from the asset browser among them, would fail silently. A failure inside the
            // handler is returned synchronously, and ui::support::run_command logs that one the same way.
            CONJURE_LOG_WARN(LOG_EDITOR, "ui: {} failed: {}", position->command, response.errorMessage);
        }
        response.id = position->id;
        response.clientId = position->clientId;
        if (!response.ok && has_flag(position->flags, command_flags::MUTATES) &&
            mBatch == nullptr && mSuppressRecording == 0) {
            mUndo->trim_links();
        }
        finish_audit(position->auditId, response.errorCode);
        mPending.erase(position);
        if (ticket == mDispatchingTicket) {
            // Completed inside its own handler: dispatch_internal returns it synchronously. Matching on the
            // ticket (not the client and id, which are not unique) keeps another request's completion that
            // lands meanwhile in the queue where it belongs.
            mSynchronousResponse = std::move(response);
            return;
        }
        mCompleted.push_back(std::move(response));
    }

    void command_dispatcher::complete_mutation(u64 ticket, command_outcome outcome) {
        const auto position = std::find_if(mPending.begin(), mPending.end(), [ticket](const pending_request &pending) {
            return pending.ticket == ticket;
        });
        if (position == mPending.end()) {
            CONJURE_ASSERT(false, "command_dispatcher::complete_mutation: ticket {} is not pending", ticket);
            return;
        }
        if (!has_flag(position->flags, command_flags::MUTATES)) {
            // A programmer error in the handler: answer with the result, as succeed() would, and record nothing.
            CONJURE_ASSERT(false, "command_dispatcher::complete_mutation: '{}' does not mutate", position->command);
            protocol_response plain = {};
            plain.ok = true;
            plain.result = std::move(outcome.result);
            complete(ticket, std::move(plain));
            return;
        }
        protocol_request request = {};
        request.id = position->id;
        request.command = position->command;
        request.args = position->args;
        request.coalesceKey = position->coalesceKey;
        request.allowUnrecorded = position->allowUnrecorded;
        request.clientId = position->clientId;
        const command_flags flags = position->flags;
        protocol_response response = conclude_mutation(flags, request, outcome);
        if (ticket != mDispatchingTicket) {
            // One completed inside its handler returns through dispatch(), which offers it.
            offer_unrecorded(request, response);
        }
        complete(ticket, std::move(response));
    }

    scene_note command_dispatcher::note_scene() {
        if (mContext->selection().scene_selected()) {
            return scene_note{mSceneSelection, mContext->scene_dirty()};
        }
        if (!mSelectionChanged.is_active()) {
            mSelectionChanged = mContext->selection().on_changed().subscribe([this]() {
                mNotedSelection.reset();
            });
            mNotedSelection.reset();
        }
        if (mNotedSelection == nullptr) {
            mNotedSelection = std::make_shared<const std::vector<core::uuid>>(selection_of(*mContext));
        }
        return scene_note{mNotedSelection, mContext->scene_dirty()};
    }

    bool command_dispatcher::pending_allows_unrecorded(u64 ticket) const noexcept {
        for (const pending_request &pending : mPending) {
            if (pending.ticket == ticket) {
                protocol_request request = {};
                request.command = pending.command;
                request.allowUnrecorded = pending.allowUnrecorded;
                request.clientId = pending.clientId;
                return allows_unrecorded(request);
            }
        }
        return false;
    }

    bool command_dispatcher::is_pending(u64 ticket) const noexcept {
        for (const pending_request &pending : mPending) {
            if (pending.ticket == ticket) {
                return true;
            }
        }
        return false;
    }

    core::result<std::vector<protocol_response>> command_dispatcher::run_batch(
      const core::json::value &commands,
      std::string_view label,
      bool atomic,
      u32 clientId,
      core::json::document &outDetails,
      file_history_step files
    ) {
        if (mBatch != nullptr) {
            return core::make_error(protocol_error_code::INVALID_ARGS, "editor.batch cannot be nested");
        }
        if (!commands.is_array()) {
            return core::make_error(protocol_error_code::INVALID_ARGS, "args.commands: expected an array");
        }
        // Reject children that may not run inside a batch before anything executes (D4).
        usize index = 0;
        for (const core::json::value child : commands) {
            const core::json::value name = child["cmd"];
            if (!child.is_object() || !name.is_string()) {
                outDetails.set("failedIndex", index);
                return core::make_error(
                  protocol_error_code::INVALID_ARGS,
                  std::format("args.commands[{}]: expected {{cmd, args}}", index)
                );
            }
            if (child["document"].is_valid()) {
                // One document per batch. Ignoring this would run the child in the wrong one.
                outDetails.set("failedIndex", index);
                return core::make_error(
                  protocol_error_code::INVALID_ARGS,
                  std::format("args.commands[{}]: pass \"document\" beside editor.batch, not in its commands", index)
                );
            }
            const command_descriptor *descriptor = mRegistry->find(name.as_string());
            if (descriptor == nullptr) {
                outDetails.set("failedIndex", index);
                return core::make_error(
                  protocol_error_code::UNKNOWN_COMMAND,
                  std::format("args.commands[{}]: unknown command '{}'", index, echoed_name(name.as_string()))
                );
            }
            if (has_flag(descriptor->flags, command_flags::NOT_IN_BATCH)) {
                outDetails.set("failedIndex", index);
                return core::make_error(
                  protocol_error_code::INVALID_ARGS,
                  std::format("args.commands[{}]: '{}' cannot run inside a batch", index, name.as_string())
                );
            }
            ++index;
        }

        batch_state batch = {};
        const bool wasDirty = mContext->scene_dirty();
        bool canRestore = true;
        batch.entry.label = std::string(label);
        batch.entry.clientId = clientId;
        mBatch = &batch;
        std::vector<protocol_response> responses = {};
        std::optional<core::error> failure = std::nullopt;
        index = 0;
        for (const core::json::value child : commands) {
            protocol_request request = {};
            request.id = make_id(static_cast<i64>(index));
            request.command = std::string(child["cmd"].as_string());
            const core::json::value args = child["args"];
            request.args = args.is_object() ? core::json::document::from_value(args) : core::json::document::object();
            request.clientId = clientId;
            // A synchronous event from the first child can change the second destination. Repeat
            // the ownership check just before that child, with the batch still able to roll back.
            const auto member = support::batch_history_member(*mContext, files, index);
            if (!member.has_value()) {
                failure = core::error(member.get_error());
                outDetails.set("failedIndex", index);
                break;
            }
            if (!member.value().has_value()) {
                // A file and its record were both removed before undo. Nothing is left for this child.
                ++index;
                continue;
            }
            const usize inverses = batch.entry.undo.size();
            std::optional<protocol_response> response = dispatch_internal(request, *member.value());
            if (!response.has_value()) {
                // Cannot happen: NOT_IN_BATCH covers ASYNC, and dispatch_internal answers a SYNC_IN_BATCH child that
                // did not complete inside its handler with INTERNAL; keep the batch consistent anyway.
                response = make_error_response(request.id.root(), protocol_error_code::INTERNAL, "asynchronous child");
            }
            audit(request, response, true);
            const bool ok = response->ok;
            responses.push_back(std::move(*response));
            const command_descriptor *descriptor = mRegistry->find(request.command);
            if (!ok) {
                if (atomic) {
                    // A file writer can fail after a partial write. Only its own answer can clear it.
                    const bool mayAssumeClean = descriptor != nullptr &&
                      !has_flag(descriptor->flags, command_flags::ON_DISK) &&
                      (has_flag(descriptor->flags, command_flags::MUTATES) ||
                       transient_batch_child(request.command, descriptor->flags));
                    canRestore = canRestore && changed_nothing(request, responses.back(), mayAssumeClean);
                    failure = core::make_error(responses.back().errorCode, responses.back().errorMessage);
                    outDetails = responses.back().errorDetails;
                    outDetails.set("failedIndex", index);
                    break;
                }
            } else if (inverses == batch.entry.undo.size()) {
                if (descriptor == nullptr || !transient_batch_child(request.command, descriptor->flags)) {
                    canRestore = false;
                }
            }
            ++index;
        }
        mBatch = nullptr;

        if (failure.has_value()) {
            // Roll back through the recorded inverses, newest first, without recording. As a part of an undo or redo
            // step the batch uses the files of that step, which may be tried again.
            const bool forGood = mSuppressRecording == 0;
            ++mSuppressRecording;
            support::history_step step = {.isProjectLocked = mProjectLocked};
            for (usize inverseIndex = batch.entry.undo.size(); inverseIndex > 0; --inverseIndex) {
                const command_inverse &inverse = batch.entry.undo[inverseIndex - 1];
                protocol_request request = {};
                request.id = null_id();
                request.command = inverse.name;
                request.args = inverse.args;
                request.clientId = clientId;
                const auto prepared = step.prepare(*mContext, inverse.fileEdit, true, request);
                if (!prepared.has_value()) {
                    canRestore = false;
                    CONJURE_LOG_ERROR(LOG_EDITOR, "Rollback failed: {}", prepared.get_error().message());
                    continue;
                }
                if (!prepared.value()) {
                    canRestore = false;
                    continue;
                }
                support::prepare_copies(*mContext, inverse.links);
                const auto rolledBack = dispatch_internal(request, {inverse.fileEdit.get(), true});
                if (!rolledBack.has_value() || !rolledBack->ok) {
                    canRestore = false;
                    CONJURE_LOG_ERROR(
                      LOG_EDITOR,
                      "editor.batch rollback: '{}' failed: {}",
                      inverse.name,
                      rolledBack.has_value() ? rolledBack->errorMessage : "asynchronous inverse"
                    );
                } else {
                    support::restore_links(*mContext, inverse.links, true);
                    step.complete(*mContext, inverse.fileEdit, true);
                    if (forGood) {
                        release_files_of(inverse);
                    }
                }
            }
            --mSuppressRecording;
            if (mSuppressRecording == 0) {
                support::repair_links(*mContext);
                // The last rollback can still need an id from the first. Only the committed
                // history and open transactions can refer to these ids once repair is done.
                mUndo->trim_links();
            }
            if (!canRestore && !mUndo->frozen()) {
                mUndo->forget_save_point();
            }
            outDetails.set("batchUnchanged", canRestore);
            // A file command such as prefab.apply may also change the scene's links.
            const bool restoreMark = canRestore && mContext->scene_dirty() != wasDirty;
            if (restoreMark) {
                mContext->set_scene_dirty(wasDirty);
            }
            if (canRestore && (restoreMark || std::any_of(
              batch.fileCommands.begin(), batch.fileCommands.end(), [](const std::string &name) { return name.empty(); }
            ))) {
                // A rollback can replace entities. Announce the restored scene even during undo or redo, when
                // individual commands do not advance the revision. A file-only refusal leaves it alone.
                mContext->events().emit(
                  editor_event::SCENE_CHANGED,
                  core::json::object({
                    {"revision", mContext->bump_revision()}, {"label", "Batch taken back"}, {"cmd", "editor.batch"},
                  })
                );
            }
            return *failure;
        }

        commit_steps(std::move(batch));
        if (!atomic && mSuppressRecording == 0 && std::ranges::any_of(responses, [](const auto &child) {
                return !child.ok;
            })) {
            mUndo->trim_links();
        }
        return responses;
    }

    void command_dispatcher::commit_steps(batch_state batch) {
        const u32 clientId = batch.entry.clientId;
        // A batch dispatched as an undo or redo step records nothing: the history entry it belongs to is the one
        // being applied.
        if (!batch.entry.undo.empty() && mSuppressRecording == 0) {
            if (mUndo->frozen()) {
                keep_play_edits(batch);
            } else if (mUndo->has_transaction(clientId)) {
                for (usize entryIndex = 0; entryIndex < batch.entry.undo.size(); ++entryIndex) {
                    mUndo->record(
                      batch.entry.redo[entryIndex],
                      batch.entry.undo[entryIndex],
                      batch.entry.recordedLabels[entryIndex],
                      clientId,
                      0
                    );
                }
            } else {
                (void) mContext->push_undo_step(std::move(batch.entry));
            }
        }
    }

    core::result<core::json::document> command_dispatcher::run_step(const command_request &request, undo_entry &entry) {
        batch_state step = {};
        auto result = run_step(request, step);
        if (!result.has_value()) {
            if (entry.undo.empty() && mSuppressRecording == 0 && mBatch == nullptr) {
                mUndo->trim_links();
            }
            return result;
        }
        for (usize index = 0; index < step.entry.undo.size(); ++index) {
            entry.undo.push_back(std::move(step.entry.undo[index]));
            entry.redo.push_back(std::move(step.entry.redo[index]));
        }
        return result;
    }

    core::result<core::json::document> command_dispatcher::run_step(
      const command_request &request,
      batch_state &batch
    ) {
        if (mBatch != nullptr) {
            return core::make_error(protocol_error_code::INVALID_ARGS, "run_step cannot run inside a batch");
        }
        const command_descriptor *descriptor = mRegistry->find(request.name);
        if (descriptor != nullptr && has_flag(descriptor->flags, command_flags::NOT_IN_BATCH)) {
            return core::make_error(
              protocol_error_code::INVALID_ARGS,
              std::format("'{}' cannot run as a step of an undo entry", request.name)
            );
        }
        protocol_request wrapped = {};
        wrapped.id = null_id();
        wrapped.command = request.name;
        wrapped.args = request.args;
        wrapped.clientId = request.clientId;
        const undo_move_scope moving(mContext->undo_payloads());
        batch.entry.clientId = request.clientId;
        mBatch = &batch;
        std::optional<protocol_response> response = dispatch_internal(wrapped);
        mBatch = nullptr;
        if (!response.has_value()) {
            // Cannot happen: NOT_IN_BATCH covers ASYNC.
            return core::make_error(protocol_error_code::INTERNAL, "an asynchronous command ran as a step");
        }
        if (!response->ok) {
            return core::make_error(response->errorCode, response->errorMessage);
        }
        return std::move(response->result);
    }

    void command_dispatcher::rollback_steps(undo_entry &entry, usize first) {
        if (first >= entry.undo.size()) {
            return;
        }
        const undo_move_scope moving(mContext->undo_payloads());
        ++mSuppressRecording;
        support::history_step step = {.isProjectLocked = mProjectLocked};
        for (usize index = entry.undo.size(); index > first; --index) {
            const command_inverse &inverse = entry.undo[index - 1];
            protocol_request request = {};
            request.id = null_id();
            request.command = inverse.name;
            request.args = inverse.args;
            request.clientId = entry.clientId;
            const auto prepared = step.prepare(*mContext, inverse.fileEdit, true, request);
            if (!prepared.has_value()) {
                CONJURE_LOG_ERROR(LOG_EDITOR, "Rollback failed: {}", prepared.get_error().message());
                continue;
            }
            if (!prepared.value()) {
                continue;
            }
            support::prepare_copies(*mContext, inverse.links);
            const auto rolledBack = dispatch_internal(request, {inverse.fileEdit.get(), true});
            // An asset that is gone already (a client deleted it meanwhile) leaves nothing to take back.
            const bool gone = rolledBack.has_value() && !rolledBack->ok && inverse.name == "asset.delete" &&
              rolledBack->errorCode == protocol_error_code::ASSET_NOT_FOUND;
            if (rolledBack.has_value() && !rolledBack->ok && !gone) {
                CONJURE_LOG_ERROR(LOG_EDITOR, "step rollback: '{}' failed: {}", inverse.name, rolledBack->errorMessage);
            } else {
                support::restore_links(*mContext, inverse.links, true);
                step.complete(*mContext, inverse.fileEdit, true);
                release_files_of(inverse);
            }
        }
        --mSuppressRecording;
        support::repair_links(*mContext);
        if (first == 0 && mSuppressRecording == 0) {
            mUndo->trim_links();
        }
        entry.undo.erase(entry.undo.begin() + static_cast<isize>(first), entry.undo.end());
        entry.redo.erase(entry.redo.begin() + static_cast<isize>(std::min(first, entry.redo.size())), entry.redo.end());
        if (entry.recordedLabels.size() > first) {
            entry.recordedLabels.resize(first);
        }
    }

    template<typename Request, typename Opposite>
    core::result<void> command_dispatcher::dispatch_step(
      std::span<const Request> requests,
      std::span<const Opposite> opposites,
      bool undo,
      u32 clientId,
      bool *outUnchanged
    ) {
        ++mSuppressRecording;
        ++mSuppressRevision;
        const auto run = [&](
          const auto &request,
          support::history_step &step,
          bool backwards,
          bool &outRan,
          const core::json::value &opposite
        ) {
            protocol_request wrapped = {};
            wrapped.id = null_id();
            wrapped.command = request.name;
            // Only a file edit may rewrite the arguments in prepare(). Otherwise the caller owns them
            // throughout the synchronous replay, even a batch with every archived entity in it.
            if (request.fileEdit) {
                wrapped.args = request.args;
            }
            wrapped.clientId = clientId;
            outRan = false;
            const auto prepared = step.prepare(*mContext, request.fileEdit, backwards, wrapped, {}, opposite);
            if (!prepared.has_value()) {
                return step_failure{core::error(prepared.get_error()), true};
            }
            if (!prepared.value()) {
                return step_failure{};
            }
            const bool outer = std::exchange(mProjectLocked, mProjectLocked || step.projectLock.held());
            support::prepare_copies(*mContext, request.links);
            const auto args = request.fileEdit ? wrapped.args.root() : request.args.root();
            const auto response = dispatch_internal(wrapped, {request.fileEdit.get(), backwards}, args);
            mProjectLocked = outer;
            if (response.has_value() && !response->ok) {
                const std::string message = std::format(
                  "{} of '{}' failed: {}", backwards ? "undo" : "redo", request.name, response->errorMessage
                );
                // A model and its generated prefab have a stronger check of both files and records.
                const auto model = step.model_files_unchanged(*mContext, request.fileEdit, backwards);
                const bool unchanged = wrapped.command == "editor.batch" && model.has_value() ? *model :
                  model.value_or(false) || changed_nothing(wrapped, *response, step.applied);
                // Nothing failed when the step only has to wait: the command's own sentence is all there is to say.
                const bool isNotNow = unchanged && response->errorCode == protocol_error_code::BUSY;
                return step_failure{
                  core::make_error(
                    unchanged ? response->errorCode : protocol_error_code::INTERNAL,
                    std::string_view(isNotNow ? response->errorMessage : message)
                  ),
                  unchanged,
                };
            }
            // Successful history commands discard their fresh inverses. Keep the retained deletion's
            // ownership current if an IDE kept or moved the project file before this redo.
            if (!backwards && wrapped.command == "script.delete" && args["project"].as_bool() &&
              response.has_value()) {
                const bool removed = response->result.root()["projectRemoved"].as_bool();
                support::note_script_project_removal(request.fileEdit, removed);
            }
            // A restore can be a batch. Publish its identities only after the last child has succeeded.
            support::restore_links(*mContext, request.links, backwards);
            step.complete(*mContext, request.fileEdit, backwards);
            outRan = true;
            return step_failure{};
        };

        const bool wasDirty = mContext->scene_dirty();
        support::history_step step = {.isProjectLocked = mProjectLocked};
        step_failure failure = {};
        std::vector<usize> applied = {};
        for (usize count = 0; count < requests.size() && !failure.cause.has_value(); ++count) {
            const usize index = undo ? requests.size() - 1 - count : count;
            bool ran = false;
            const auto opposite = opposites.size() == requests.size() ? opposites[index].args.root() :
              core::json::value{};
            failure = run(requests[index], step, undo, ran, opposite);
            if (ran) {
                applied.push_back(index);
            }
        }
        // A failed write may still own the sibling lock. The compensating history step takes its own.
        step.projectLock.release();
        if (failure.cause.has_value() && step.applied) {
            // Halfway: back to where the step began, the newest change first. What cannot be taken back stays.
            failure.unchanged = failure.unchanged && !applied.empty() && opposites.size() == requests.size();
            if (opposites.size() != requests.size()) {
                applied.clear();
            }
            for (auto index = applied.rbegin(); index != applied.rend(); ++index) {
                support::history_step back = {.isProjectLocked = mProjectLocked};
                bool ran = false;
                const step_failure stuck = run(opposites[*index], back, !undo, ran, requests[*index].args.root());
                if (stuck.cause.has_value()) {
                    CONJURE_LOG_ERROR(LOG_EDITOR, "Taking back a part of the step: {}", stuck.cause->message());
                }
                failure.unchanged = failure.unchanged && ran;
            }
            if (failure.unchanged) {
                // The scene is as it was, but its entities may be new ones: whoever follows it has to look again.
                if (mContext->scene_dirty() != wasDirty) {
                    mContext->set_scene_dirty(wasDirty);
                }
                const u64 revision = mContext->bump_revision();
                mContext->events().emit(
                  editor_event::SCENE_CHANGED,
                  core::json::object({
                    {"revision", revision},
                    {"label", undo ? "Undo taken back" : "Redo taken back"},
                    {"cmd", undo ? "history.undo" : "history.redo"},
                  })
                );
            } else {
                const std::string message(failure.cause->message());
                failure.cause = core::make_error(protocol_error_code::INTERNAL, std::string_view(message));
            }
        }
        support::repair_links(*mContext);
        --mSuppressRevision;
        --mSuppressRecording;
        if (outUnchanged != nullptr) {
            *outUnchanged = failure.cause.has_value() && failure.unchanged;
        }
        if (failure.cause.has_value()) {
            return std::move(*failure.cause);
        }
        return core::result<void>::success();
    }

    core::result<void> command_dispatcher::dispatch_inverses(
      std::span<const command_inverse> inverses,
      u32 clientId,
      bool *outUnchanged,
      std::span<const command_request> replays
    ) {
        // A handler taking back its own work must not contribute the inverses of that rollback
        // to the surrounding batch, which would then repeat the failed change.
        batch_state *const batch = std::exchange(mBatch, nullptr);
        auto result = dispatch_step(inverses, replays, true, clientId, outUnchanged);
        mBatch = batch;
        return result;
    }

    std::vector<std::string> command_dispatcher::dispatch_independent_inverses(
      std::span<const command_inverse> inverses,
      u32 clientId,
      bool *outSkipped
    ) {
        // As in dispatch_inverses, recording this recovery in the caller's batch would undo it again.
        batch_state *const batch = std::exchange(mBatch, nullptr);
        bool skipped = false;
        support::history_step step = {.isProjectLocked = mProjectLocked};
        std::vector<std::string> stayed = {};
        ++mSuppressRecording;
        ++mSuppressRevision;
        for (usize index = inverses.size(); index > 0; --index) {
            const command_inverse &inverse = inverses[index - 1];
            protocol_request request = {};
            request.id = null_id();
            request.command = inverse.name;
            request.args = inverse.args;
            request.clientId = clientId;
            const auto prepared = step.prepare(
              *mContext, inverse.fileEdit, true, request, inverses
            );
            if (!prepared.has_value()) {
                stayed.emplace_back(prepared.get_error().message());
                continue;
            }
            if (!prepared.value()) {
                skipped = true;
                continue;
            }
            support::prepare_copies(*mContext, inverse.links);
            const auto response = dispatch_internal(request, {inverse.fileEdit.get(), true});
            // An asset or a folder that is gone already leaves nothing behind.
            if (response.has_value() && !response->ok && response->errorCode != protocol_error_code::ASSET_NOT_FOUND) {
                stayed.push_back(response->errorMessage);
            } else {
                support::restore_links(*mContext, inverse.links, true);
                step.complete(*mContext, inverse.fileEdit, true);
            }
        }
        support::repair_links(*mContext);
        --mSuppressRevision;
        --mSuppressRecording;
        mBatch = batch;
        if (outSkipped != nullptr) {
            *outSkipped = skipped;
        }
        return stayed;
    }

    core::result<void> command_dispatcher::dispatch_replays(
      std::span<const command_request> replays,
      u32 clientId,
      bool *outUnchanged,
      std::span<const command_inverse> inverses
    ) {
        return dispatch_step(replays, inverses, false, clientId, outUnchanged);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Internals

    std::optional<protocol_response> command_dispatcher::dispatch_internal(
      const protocol_request &request,
      file_history_step files,
      core::json::value heldArgs
    ) {
        const core::json::value id = request.id.root();
        const command_descriptor *descriptor = mRegistry->find(request.command);
        if (descriptor == nullptr) {
            core::json::document details = core::json::document::object();
            core::json::document suggestions = core::json::document::array();
            for (const std::string &name : mRegistry->closest_names(request.command, 3)) {
                suggestions.push_back(std::string_view(name));
            }
            details.set("didYouMean", suggestions);
            return make_error_response(
              id,
              protocol_error_code::UNKNOWN_COMMAND,
              std::format("unknown command '{}'", echoed_name(request.command)),
              std::move(details)
            );
        }

        // The scope of the client's token (D25), before anything of the request is looked at: an inspect-only
        // client learns nothing about the arguments or the state a command it may not run would have met.
        const access_level required = required_access(descriptor->flags);
        const access_level granted = access_of_client(request.clientId);
        if (granted < required) {
            return make_error_response(
              id,
              protocol_error_code::UNAUTHORISED,
              std::format(
                "'{}' needs {} access and this client has {}: the inspect-only token runs the commands flagged "
                "read_only, the full-control token every command",
                request.command,
                to_string(required),
                to_string(granted)
              ),
              core::json::object({{"required", to_string(required)}, {"granted", to_string(granted)}})
            );
        }

        const compiled_schema *schema = mRegistry->args_schema(request.command);
        const core::json::value args = heldArgs.is_valid() ? heldArgs : request.args.root();
        if (schema != nullptr) {
            // Validate the public part of the recorded step. The handler still needs the original arguments.
            std::optional<core::json::document> stripped = std::nullopt;
            if (mSuppressRecording > 0) {
                for (const auto &[command, key] : HISTORY_KEYS) {
                    if (command == request.command && args.contains(key)) {
                        stripped.emplace(core::json::document::from_value(args));
                        (void) stripped->erase(key);
                        break;
                    }
                }
            }
            const auto checked = stripped ? stripped->root() : args;
            const core::result<void> valid = schema->validate(
              checked.is_valid() ? checked : core::json::document::object().root(),
              "args"
            );
            if (!valid.has_value()) {
                return make_error_response(id, protocol_error_code::INVALID_ARGS, valid.get_error().message());
            }
        }

        const auto *target = mContext->editing_prefab();
        const auto *front = mContext->viewed_prefab();
        const bool navigation = prefab_navigation(request.command);
        // An expired token must never fall through to an identically named entity in the scene.
        if ((request.document != 0 && (!front || front->token != request.document)) ||
          (navigation && (target || (request.document == 0 && (front || request.command != "prefab.open"))))) {
            return make_error_response(
              id, protocol_error_code::STALE_STATE, "Check the current document with editor.state."
            );
        }
        if (request.document != 0 && !navigation && !target) {
            return make_error_response(id, protocol_error_code::BUSY, "This prefab is read-only.");
        }
        if (target && target->agent && mSuppressRecording == 0 &&
          (request.command == "editor.begin_transaction" || request.command == "editor.end_transaction" ||
          request.command == "entity.restore" || request.command == "scene.restore_text" ||
          request.command == "script.open")) {
            return make_error_response(id, protocol_error_code::BUSY, "Use a prefab edit or an atomic editor.batch.");
        }
        // Inner Apply owns a project file step and must never be folded into a draft batch.
        // Both operations require the explicit document token, even from a local panel.
        const bool copyAction = target && request.document != 0 && !mBatch && !mSuppressRecording &&
          (request.command == "prefab.apply" || request.command == "prefab.revert");
        const bool documentFile = target && ((mSuppressRecording > 0 && files.edit) ||
          (mBatch && !mBatch->documentFileStep.empty() && mBatch->documentFileStep == request.command));
        if (&mContext->dispatcher() != this ||
            (target && (target != front || (request.clientId != 0 && !target->agent && mSuppressRecording == 0) ||
              !(support::draft_command(request.command) || documentFile || copyAction)))) {
            return make_error_response(id, protocol_error_code::BUSY, "This action cannot edit the open prefab.");
        }
        if (target && !has_flag(descriptor->flags, command_flags::READ_ONLY) &&
          (request.command.starts_with("entity.") || request.command.starts_with("component.") ||
          request.command.starts_with("script.") || request.command.starts_with("history.") || documentFile ||
          copyAction || request.command == "prefab.instantiate" || request.command == "scene.restore_text") &&
          !target->can_edit(*mContext)) {
            return make_error_response(id, protocol_error_code::BUSY, "This prefab is read-only.");
        }
        if (!target && mContext->viewed_prefab() && support::blocked_in_prefab(*mRegistry, request.command, args)) {
            return make_error_response(
              id, protocol_error_code::BUSY,
              std::format("A prefab is open for viewing. Choose Back before using '{}'.", request.command)
            );
        }
        const bool isStale = request.heldSince.has_value() && *request.heldSince != mContext->moment();
        if (isStale && acts_on_scene(*descriptor, args)) {
            return make_error_response(
              id,
              protocol_error_code::STALE_STATE,
              std::format(
                "'{}' was not carried out: another scene was opened or Play changed while the request waited",
                request.command
              )
            );
        }

        core::json::document preconditionDetails = core::json::document::object();
        const std::optional<protocol_error_code> refused = check_preconditions(*descriptor, preconditionDetails);
        if (refused.has_value()) {
            std::string message = "";
            switch (*refused) {
                case protocol_error_code::PROJECT_NOT_OPEN:
                    message = std::format("'{}' needs an open project", request.command);
                    break;
                case protocol_error_code::SAFE_MODE:
                    message = std::format(
                      "'{}' is off in Safe Mode. Trust the project with project.trust, then open it again with "
                      "project.open.",
                      request.command
                    );
                    break;
                case protocol_error_code::SCENE_NOT_OPEN:
                    message = std::format("'{}' needs an open scene", request.command);
                    break;
                default:
                    message = std::format(
                      "'{}' is not allowed in the {} play state",
                      request.command,
                      to_string(mContext->play().state())
                    );
                    break;
            }
            return make_error_response(id, *refused, std::move(message), std::move(preconditionDetails));
        }

        // Each batch member goes through this check, so a batch of reads stays available during a drag.
        if (request.clientId != 0 && mSuppressRecording == 0 && request.command != "editor.batch" &&
            mContext->is_dragging() && support::waits_for_drag(*descriptor)) {
            return make_error_response(
              id, protocol_error_code::BUSY, "An edit is in progress in the editor. Retry after the drag ends."
            );
        }

        const core::json::document emptyArgs = core::json::document::object();
        command_invocation invocation{*mContext, args.is_valid() ? args : emptyArgs.root(), request.clientId, {}, {}};
        invocation.takingBack = mSuppressRecording > 0;
        invocation.removeScript = mBatch != nullptr ? mBatch->removeScript : nullptr;
        invocation.files = files;
        invocation.allowUnrecorded = allows_unrecorded(request);
        invocation.mayDiscard = request.changedScene != mContext->scene_generation();
        invocation.heldSince = request.heldSince;
        // Only a scene edit that gets an undo record can turn out too large for one and be put back.
        const bool mayBePutBack = has_flag(descriptor->flags, command_flags::MUTATES) &&
          !has_flag(descriptor->flags, command_flags::ASYNC) && !has_flag(descriptor->flags, command_flags::NO_UNDO) &&
          !has_flag(descriptor->flags, command_flags::ON_DISK) && mSuppressRecording == 0 && !mUndo->frozen();
        std::optional<scene_note> before = std::nullopt;
        if (mayBePutBack) {
            before = note_scene();
        }

        if (has_flag(descriptor->flags, command_flags::ASYNC)) {
            const auto busy = [this, &id, &request]() {
                return make_error_response(
                  id,
                  protocol_error_code::BUSY,
                  std::format(
                    "client {} already has {} pending asynchronous requests",
                    request.clientId,
                    mMaxPendingPerClient
                  )
                );
            };
            // Only a request left parked counts toward the cap. One that must complete inside its handler (a batch
            // child, a replay of an undo or redo step) cannot stay parked and is never refused; a SYNC_IN_BATCH
            // request may finish inside its handler anywhere (a resident prefab) and is checked once it returns.
            const bool syncInBatch = has_flag(descriptor->flags, command_flags::SYNC_IN_BATCH);
            if (!requires_synchronous_completion() && !syncInBatch &&
              pending_count(request.clientId) >= mMaxPendingPerClient) {
                return busy();
            }
            const u64 ticket = mNextTicket;
            ++mNextTicket;
            pending_request pending = {};
            pending.id = request.id;
            pending.command = request.command;
            if (has_flag(descriptor->flags, command_flags::MUTATES)) {
                // complete_mutation records the request as the replay unless the outcome names another one.
                pending.args = request.args;
            }
            pending.ticket = ticket;
            pending.coalesceKey = request.coalesceKey;
            pending.allowUnrecorded = request.allowUnrecorded;
            pending.flags = descriptor->flags;
            // Only the entity form marks an instance in the scene. The model form creates a file alone.
            if (request.command == "prefab.create" && args.contains("asset")) {
                pending.flags |= command_flags::ON_DISK;
            }
            pending.clientId = request.clientId;
            pending.deadlineSeconds = now_seconds() + mAsyncTimeoutSeconds;
            pending.goesFirst = request.goesFirst && changes_scene_or_play(request);
            mPending.push_back(std::move(pending));
            invocation.reply = async_reply(*this, ticket);
            // A handler may complete its reply before returning (an export or a screenshot refused up front, a
            // prefab command inside a batch): complete() parks that response here instead of the queue. Saved and
            // restored so a handler that dispatches further requests cannot disturb an outer one.
            const u64 outerTicket = mDispatchingTicket;
            std::optional<protocol_response> outerSynchronous = std::move(mSynchronousResponse);
            mDispatchingTicket = ticket;
            mSynchronousResponse.reset();
            core::result<command_outcome> outcome = descriptor->handler(invocation);
            std::optional<protocol_response> synchronous = std::move(mSynchronousResponse);
            mDispatchingTicket = outerTicket;
            mSynchronousResponse = std::move(outerSynchronous);
            const auto release = [this, ticket]() {
                std::erase_if(mPending, [ticket](const pending_request &entry) {
                    return entry.ticket == ticket;
                });
            };
            if (!outcome.has_value()) {
                // The handler failed before arming its reply: answer synchronously and free the slot.
                release();
                return make_error_response(
                  id,
                  classify_error(outcome.get_error()),
                  outcome.get_error().message(),
                  std::move(invocation.errorDetails)
                );
            }
            // The recording, the dirty flag, the revision and scene.changed of an ASYNC | MUTATES command belong to
            // its completion (complete_mutation), which ran already when the handler answered synchronously.
            if (synchronous.has_value()) {
                return synchronous;
            }
            if (requires_synchronous_completion()) {
                // A batch child or a replay that answered later would land outside the entry, the rollback or the
                // undo step it belongs to: its reply is dropped, so a later completion is ignored.
                release();
                CONJURE_LOG_ERROR(
                  LOG_EDITOR,
                  "{}: '{}' did not complete inside its handler in a batch or an undo / redo step",
                  to_string(protocol_error_code::INTERNAL),
                  request.command
                );
                return make_error_response(
                  id,
                  protocol_error_code::INTERNAL,
                  std::format("'{}' must complete inside a batch or an undo / redo step", request.command)
                );
            }
            if (syncInBatch && exceeds_pending_limit(request.clientId)) {
                // Left parked beyond the cap: refused, and its reply dropped, as a timed-out one is (the handler
                // changes nothing for a reply that is no longer valid). The prefab commands refuse before parking.
                release();
                return busy();
            }
            // Neither the client nor its wire id distinguishes two outstanding requests. Follow the
            // ticket even when this handler dispatched a second command or completed an older one.
            const auto parked = std::ranges::find(mPending, ticket, &pending_request::ticket);
            if (parked != mPending.end()) {
                parked->auditId = request.waited ? request.auditId : audit(request, std::nullopt, false);
            }
            return std::nullopt;
        }

        const usize linkBytes = mayBePutBack ? support::history_bytes(mUndo->mLinks) : 0;
        core::result<command_outcome> outcome = descriptor->handler(invocation);
        if (!outcome.has_value()) {
            if (mayBePutBack && mBatch == nullptr && linkBytes != support::history_bytes(mUndo->mLinks)) {
                mUndo->trim_links();
            }
            return make_error_response(
              id,
              classify_error(outcome.get_error()),
              outcome.get_error().message(),
              std::move(invocation.errorDetails)
            );
        }
        command_outcome &value = outcome.value();
        if (!target && mContext->viewed_prefab() && request.command == "editor.batch") {
            // Only reads got through. Do not announce a change to the parked level.
            value.result.set("revision", mContext->revision());
            return make_ok_response(id, std::move(value.result));
        }
        if (has_flag(descriptor->flags, command_flags::MUTATES)) {
            value.before = std::move(before);
            return conclude_mutation(descriptor->flags, request, value);
        }
        if (!value.result.root().is_object()) {
            value.result = core::json::document::object();
        }
        return make_ok_response(id, std::move(value.result));
    }

    bool command_dispatcher::allows_unrecorded(const protocol_request &request) const noexcept {
        if (mContext->editing_prefab() || mBatch != nullptr || mSuppressRecording > 0) {
            return false;
        }
        if (request.allowUnrecorded) {
            return true;
        }
        const bool wouldAsk = request.clientId == 0 && mContext->unrecorded_prompt_enabled();
        if (!wouldAsk || mContext->user_settings().warnUnrecorded) {
            return false;
        }
        const command_descriptor *descriptor = mRegistry->find(request.command);
        return descriptor != nullptr && !has_flag(descriptor->flags, command_flags::DELETES);
    }

    void command_dispatcher::offer_unrecorded(const protocol_request &request, protocol_response &response) {
        if (mContext->editing_prefab() || response.ok ||
            response.errorCode != protocol_error_code::UNDO_TOO_LARGE || request.clientId != 0) {
            return;
        }
        const core::json::value details = response.errorDetails.root();
        if (!details["allowable"].as_bool(false)) {
            return;
        }
        unrecorded_request asked = {};
        asked.request = request;
        asked.label = std::string(details["label"].as_string());
        asked.reason = std::string(details["reason"].as_string());
        const u64 neededBytes = details["neededBytes"].as_u64();
        asked.neededBytes = neededBytes;
        asked.limitBytes = details["limitBytes"].as_u64();
        if (details["limit"].as_string() == "size" && neededBytes <= u64{MAX_UNDO_SIZE_MIB} * MIB) {
            asked.neededSizeMib = (neededBytes + MIB - 1) / MIB;
        }
        const command_descriptor *descriptor = mRegistry->find(request.command);
        asked.deletes = descriptor != nullptr && has_flag(descriptor->flags, command_flags::DELETES);
        response.asked = mContext->raise_unrecorded_prompt(std::move(asked));
    }

    bool command_dispatcher::acts_on_scene(const command_descriptor &descriptor, const core::json::value &args) const {
        if (descriptor.name != "editor.batch") {
            return is_scene_command(descriptor, args);
        }
        // Element by element: an index walks the array from its start, and a batch can hold a million commands. One
        // batch inside another is refused before anything runs, so this looks no deeper.
        for (const core::json::value child : args["commands"]) {
            const command_descriptor *command = mRegistry->find(child["cmd"].as_string(""));
            if (command != nullptr && is_scene_command(*command, child["args"])) {
                return true;
            }
        }
        return false;
    }

    std::optional<protocol_error_code> command_dispatcher::check_preconditions(
      const command_descriptor &descriptor,
      core::json::document &details
    ) const {
        if (has_flag(descriptor.flags, command_flags::REQUIRES_PROJECT) && !mContext->has_project()) {
            return protocol_error_code::PROJECT_NOT_OPEN;
        }
        // The one place that holds a project's code back from everybody who asks for it: the window, a protocol
        // client, --exec, a batch, --export, and the editor's own compiles all come through here.
        if (has_flag(descriptor.flags, command_flags::RUNS_PROJECT_CODE) && mContext->safe_mode()) {
            return protocol_error_code::SAFE_MODE;
        }
        if (has_flag(descriptor.flags, command_flags::REQUIRES_SCENE) && !mContext->has_scene()) {
            return protocol_error_code::SCENE_NOT_OPEN;
        }
        const play_state state = mContext->play().state();
        if (has_flag(descriptor.flags, command_flags::EDITING_ONLY) && state != play_state::EDITING) {
            details.set("state", to_string(state));
            return protocol_error_code::WRONG_PLAY_STATE;
        }
        if (has_flag(descriptor.flags, command_flags::PLAYING_ONLY) && state == play_state::EDITING) {
            details.set("state", to_string(state));
            return protocol_error_code::WRONG_PLAY_STATE;
        }
        return std::nullopt;
    }

    protocol_response command_dispatcher::conclude_mutation(
      command_flags flags,
      const protocol_request &request,
      command_outcome &outcome
    ) {
        if (!outcome.result.root().is_object()) {
            outcome.result = core::json::document::object();
        }
        // A preview is checked like the eventual deletion, but has no revision or history effect.
        if ((request.command == "asset.delete_folder" || request.command == "asset.delete" ||
               request.command == "asset.move") &&
            outcome.result.root()["dryRun"].as_bool()) {
            outcome.result.set("revision", mContext->revision());
            return make_ok_response(request.id.root(), std::move(outcome.result));
        }
        // An undoable scene edit can explicitly report no change (script.relink with identical names). Keep
        // both the saved mark and the revision. A file operation without a record can still change the database.
        if (outcome.skipRecording && !outcome.inverse.has_value() && !outcome.unrecorded &&
            has_flag(flags, command_flags::REQUIRES_SCENE) && !has_flag(flags, command_flags::NO_UNDO) &&
            !has_flag(flags, command_flags::ON_DISK)) {
            outcome.result.set("revision", mContext->revision());
            return make_ok_response(request.id.root(), std::move(outcome.result));
        }
        const bool recorded = !has_flag(flags, command_flags::NO_UNDO) && !outcome.skipRecording &&
          mSuppressRecording == 0 && (!mUndo->frozen() || has_flag(flags, command_flags::ON_DISK));
        if (recorded && !outcome.unrecorded && outcome.inverse.has_value()) {
            support::remember_creation(*mContext, *outcome.inverse);
            if (!outcome.replay.has_value()) {
                outcome.replay = command_request{request.command, request.args};
            }
            const auto measured = [this, &outcome]() {
                return mUndo->with_links(
                  undo_stack::size_of(outcome.label, *outcome.replay, *outcome.inverse),
                  std::span(&*outcome.inverse, 1),
                  std::span(&*outcome.replay, 1)
                );
            };
            undo_size size = measured();
            if (!mUndo->fits(size) && support::drop_held_files(*outcome.inverse)) {
                // The older files a model's new export converted stay converted, and the import is not refused
                // for them: each part of the step was asked on its own, and only the sum is too large.
                size = measured();
            }
            if (!mUndo->fits(size)) {
                const undo_excess excess = excess_of(size);
                if (!allows_unrecorded(request)) {
                    return put_back(flags, request, outcome, excess);
                }
                outcome.unrecorded = true;
                outcome.unrecordedReason = excess.reason;
                support::expire_undo_files(outcome);
            }
        }
        if (outcome.unrecorded) {
            mContext->start_new_history(request.command, outcome.label, outcome.unrecordedReason);
            outcome.result.set("unrecorded", true);
        }
        // A file step since Save may have moved the cursor without editing this scene. Remember
        // the clean position before recording, including the first edit of a batch or drag.
        if (recorded && !mUndo->frozen() && !has_flag(flags, command_flags::ON_DISK) &&
            !outcome.unrecorded && !mContext->scene_dirty()) {
            mUndo->mark_saved();
        }
        record_outcome(flags, request, outcome);
        // Only a scene edit makes the scene differ from its file. An ON_DISK command changes the project's files,
        // not the scene (code sweep F473); a NO_UNDO one (editor.batch) leaves the flag to the commands it runs. An
        // undo or redo step dirties through the inverses and replays it dispatches, by the same rule.
        if (!has_flag(flags, command_flags::NO_UNDO) && !has_flag(flags, command_flags::ON_DISK)) {
            mContext->set_scene_dirty(true);
        }
        if (mSuppressRevision > 0) {
            // An undo or redo step: history.undo / redo bump the revision and announce the step once.
            return make_ok_response(request.id.root(), std::move(outcome.result));
        }
        return announce_mutation(request, outcome.label, std::move(outcome.result));
    }

    protocol_response command_dispatcher::announce_mutation(
      const protocol_request &request,
      std::string_view label,
      core::json::document result
    ) {
        const u64 revision = mContext->bump_revision();
        result.set("revision", revision);
        mContext->events().emit(
          editor_event::SCENE_CHANGED,
          core::json::object({
            {"revision", revision},
            {"label", label},
            {"cmd", std::string_view(request.command)},
          })
        );
        return make_ok_response(request.id.root(), std::move(result));
    }

    command_dispatcher::undo_excess command_dispatcher::excess_of(const undo_size &size) const {
        using core::str::format_bytes;
        undo_excess excess = {};
        if (size.memory > mUndo->byte_budget()) {
            excess.limit = "memory";
            excess.neededBytes = size.memory;
            excess.limitBytes = mUndo->byte_budget();
            excess.reason = std::format(
              "It needs {} of undo data in memory and one step may use {}.",
              format_bytes(excess.neededBytes),
              format_bytes(excess.limitBytes)
            );
        } else {
            excess.limit = "size";
            excess.neededBytes = size.total();
            excess.limitBytes = mUndo->size_limit();
            excess.reason = std::format(
              "It needs {} of undo history and the limit is {}.",
              format_bytes(excess.neededBytes),
              format_bytes(excess.limitBytes)
            );
        }
        return excess;
    }

    core::error command_dispatcher::too_large(
      std::string_view label,
      const undo_excess &excess,
      core::json::document &outDetails
    ) const {
        const bool allowable = mBatch == nullptr;
        outDetails.set("label", label);
        outDetails.set("reason", std::string_view(excess.reason));
        outDetails.set("neededBytes", excess.neededBytes);
        outDetails.set("limitBytes", excess.limitBytes);
        outDetails.set("limit", excess.limit);
        outDetails.set("allowable", allowable);
        return core::make_error(
          protocol_error_code::UNDO_TOO_LARGE,
          std::format(
            "{}: too large to undo. {} Nothing was changed. {}",
            label,
            excess.reason,
            allowable ? "Send the request with \"allowUnrecorded\": true to run it without an undo record; the undo "
                        "history then starts again from empty." :
                        "It cannot run without an undo record as part of a batch: send it on its own."
          )
        );
    }

    core::result<undo_keeping> command_dispatcher::refuse_undo(
      command_invocation &invocation,
      std::string_view label,
      const undo_excess &excess
    ) const {
        if (!invocation.allowUnrecorded) {
            return too_large(label, excess, invocation.errorDetails);
        }
        invocation.unrecordedReason = excess.reason;
        return undo_keeping::UNRECORDED;
    }

    core::result<undo_keeping> command_dispatcher::reserve_undo(
      command_invocation &invocation,
      std::string_view label,
      const undo_size &size
    ) {
        if (mSuppressRecording > 0 || mUndo->fits(size)) {
            return undo_keeping::RECORDED;
        }
        return refuse_undo(invocation, label, excess_of(size));
    }

    core::result<undo_keeping> command_dispatcher::refuse_undo_files(
      command_invocation &invocation,
      std::string_view label,
      u64 bytes,
      std::string_view cause
    ) {
        if (cause.ends_with('.')) {
            cause.remove_suffix(1);     // a message of the operating system: the reason ends the sentence itself
        }
        undo_excess excess = {};
        excess.limit = "copy";
        excess.neededBytes = bytes;
        excess.limitBytes = mUndo->memory_budget();
        excess.reason = std::format(
          "What it replaces or removes ({}) cannot be kept in the project's .conjure/undo folder: {}.",
          core::str::format_bytes(bytes),
          cause
        );
        return refuse_undo(invocation, label, excess);
    }

    protocol_response command_dispatcher::put_back(
      command_flags flags,
      const protocol_request &request,
      const command_outcome &outcome,
      const undo_excess &excess
    ) {
        const bool editsScene = !has_flag(flags, command_flags::ON_DISK);
        const std::optional<scene_note> &before = outcome.before;
        const bool wasDirty = before.has_value() ? before->dirty : mContext->scene_dirty();
        core::result<void> restored = dispatch_inverses(std::span(&*outcome.inverse, 1), request.clientId);
        if (restored.has_value() && support::was_left_alone(outcome.inverse->fileEdit)) {
            restored = support::io_error("its files changed meanwhile");
        }
        if (restored.has_value()) {
            if (mBatch == nullptr && !has_flag(flags, command_flags::ASYNC)) {
                mUndo->trim_links();
            }
            release_files_of(*outcome.inverse);
            if (mContext->scene_dirty() != wasDirty) {
                mContext->set_scene_dirty(wasDirty);
            }
            if (before.has_value()) {
                if (before->selection == mSceneSelection) {
                    mContext->selection().select_scene();
                } else {
                    mContext->selection().set(*before->selection);
                }
                if (mContext->has_scene()) {
                    mContext->selection().rebuild(mContext->scene());
                }
            }
            core::json::document details = core::json::document::object();
            const core::error refused = too_large(outcome.label, excess, details);
            return make_error_response(
              request.id.root(), protocol_error_code::UNDO_TOO_LARGE, refused.message(), std::move(details)
            );
        }
        const std::string message = std::format(
          "{}: too large to undo and it could not be put back ({}); the change stands and the undo history starts "
          "again from empty",
          outcome.label,
          restored.get_error().message()
        );
        CONJURE_LOG_ERROR(LOG_EDITOR, "{}", message);
        mContext->start_new_history(request.command, outcome.label, excess.reason);
        if (editsScene) {
            mContext->set_scene_dirty(true);
        }
        (void) announce_mutation(
          request, std::format("{} (not recorded)", outcome.label), core::json::document::object()
        );
        auto failure = make_error_response(request.id.root(), protocol_error_code::INTERNAL, message);
        if (mBatch != nullptr) {
            failure.errorDetails.set("unchanged", false);
        }
        return failure;
    }

    void command_dispatcher::record_outcome(
      command_flags flags,
      const protocol_request &request,
      command_outcome &outcome
    ) {
        if (has_flag(flags, command_flags::NO_UNDO) || outcome.skipRecording || outcome.unrecorded) {
            return;
        }
        if (!outcome.inverse.has_value()) {
            // A programmer error in the handler, never a reason to abort the editor: the mutation stands and is
            // simply not undoable.
            if (!mUndo->frozen() && !has_flag(flags, command_flags::ON_DISK)) {
                mUndo->forget_save_point();
            }
            CONJURE_LOG_ERROR(
              LOG_EDITOR,
              "{}: mutating command '{}' returned no inverse; the edit is not recorded for undo",
              to_string(protocol_error_code::INTERNAL),
              request.command
            );
            return;
        }
        command_request replay = {};
        if (outcome.replay.has_value()) {
            replay = std::move(*outcome.replay);
        } else {
            replay.name = request.command;
            replay.args = request.args;
        }
        replay.fileEdit = outcome.inverse->fileEdit;
        replay.links = outcome.inverse->links;
        replay.clientId = request.clientId;
        support::name_file_edit(replay.fileEdit, request.command);
        const u64 coalesceKey = request.coalesceKey;
        replay.coalesceKey = coalesceKey;
        const bool onDisk = has_flag(flags, command_flags::ON_DISK);
        // A running batch always collects its children's inverses, even while playing or while the batch itself
        // runs as an undo or redo step: its atomic rollback needs them. run_batch decides afterwards whether the
        // collected entry reaches the stack.
        if (mBatch != nullptr) {
            if (!onDisk && mUndo->frozen()) {
                note_touched(outcome, mBatch->touched);
            }
            mBatch->entry.undo.push_back(std::move(*outcome.inverse));
            mBatch->entry.redo.push_back(std::move(replay));
            mBatch->entry.recordedLabels.push_back(outcome.label);
            mBatch->fileCommands.push_back(onDisk ? request.command : std::string());
            if (mBatch->entry.label.empty()) {
                mBatch->entry.label = outcome.label;
            }
            return;
        }
        if (mSuppressRecording > 0) {
            return;
        }
        if (mUndo->frozen()) {
            // Playing: play.stop restores the scene, so a scene edit has nothing to undo, but it does not restore
            // the project's files, so a file edit keeps its inverse until then (D9, D21).
            if (onDisk) {
                mContext->play().keep_file_edit(request.command, std::move(replay), std::move(*outcome.inverse));
                return;
            }
            std::vector<core::uuid> touched = {};
            note_touched(outcome, touched);
            mContext->play().note_unrecorded_edit(touched);
            // Who made the edit, for the Persist panel's "Changed by" (play_edit_log.h).
            mContext->play().note_play_edit(*outcome.inverse, outcome.result.root(), request.clientId);
            return;
        }
        mUndo->record(
          std::move(replay),
          std::move(*outcome.inverse),
          outcome.label,
          request.clientId,
          coalesceKey
        );
    }

    access_level command_dispatcher::access_of_client(u32 clientId) const noexcept {
        const protocol_server *server = mContext->server();
        // Without a server every caller is in-process code (tests, the UI): the editor itself.
        return server == nullptr ? access_level::FULL_CONTROL : server->access_of_client(clientId);
    }

    void command_dispatcher::finish_audit(core::uuid id, protocol_error_code error) const {
        if (!id.is_null() && mContext->server() != nullptr) {
            mContext->server()->audit().finish(id, error);
        }
    }

    core::uuid command_dispatcher::audit(
      const protocol_request &request,
      const std::optional<protocol_response> &response,
      bool batchChild
    ) const {
        protocol_server *server = mContext->server();
        if (server == nullptr) {
            return {};
        }
        audit_entry entry = {};
        entry.command = request.command;
        entry.args = request.args.root();
        entry.clientId = request.clientId;
        entry.ok = !response.has_value() || response->ok;
        entry.error = response.has_value() ? response->errorCode : protocol_error_code::NONE;
        entry.async = !response.has_value();
        entry.batchChild = batchChild;
        entry.allowUnrecorded = request.allowUnrecorded;
        return server->record_command(entry);
    }

    void command_dispatcher::keep_play_edits(batch_state &batch) {
        bool sceneEdit = false;
        const core::json::document noResult = core::json::document::object();
        for (usize index = 0; index < batch.entry.undo.size(); ++index) {
            const std::string &fileCommand = batch.fileCommands[index];
            if (fileCommand.empty()) {
                sceneEdit = true;
                // A batch's scene edits are logged once it succeeded: a rolled-back one changed nothing.
                mContext->play().note_play_edit(batch.entry.undo[index], noResult.root(), batch.entry.clientId);
                continue;
            }
            mContext->play().keep_file_edit(
              fileCommand,
              std::move(batch.entry.redo[index]),
              std::move(batch.entry.undo[index])
            );
        }
        if (sceneEdit) {
            mContext->play().note_unrecorded_edit(batch.touched);
        }
    }

    void command_dispatcher::note_touched(const command_outcome &outcome, std::vector<core::uuid> &outTouched) const {
        // The result's guid and guids and the entity, entities and sets keys of an inverse or inverse batch step
        // must name only entities the command changed. A destroyed entity has no row to mark.
        const core::json::value result = outcome.result.root();
        append_guid(result["guid"], outTouched);
        for (const core::json::value guid : result["guids"]) {
            append_guid(guid, outTouched);
        }
        if (!outcome.inverse.has_value()) {
            return;
        }
        const auto append_targets = [&outTouched](const core::json::value &args) {
            append_guid(args["entity"], outTouched);
            for (const core::json::value guid : args["entities"]) {
                append_guid(guid, outTouched);
            }
            for (const core::json::value set : args["sets"]) {
                append_guid(set["entity"], outTouched);
            }
        };
        const core::json::value args = outcome.inverse->args.root();
        append_targets(args);
        if (outcome.inverse->name == "editor.batch") {
            // prefab.unpack names each affected member in a component.add step. Batches cannot nest.
            for (const core::json::value step : args["commands"]) {
                append_targets(step["args"]);
            }
        }
    }

    f64 command_dispatcher::now_seconds() const noexcept {
        if (mClock != nullptr) {
            return mClock->now_seconds();
        }
        return mContext->engine().clock().now_seconds();
    }
}
