#pragma once

#include "conjure/editor/command_registry.h"
#include "conjure/editor/editor_command.h"
#include "conjure/editor/protocol/access_token.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/editor/undo_stack.h"

#include "conjure/core/api.h"
#include "conjure/core/clock.h"
#include "conjure/core/event.h"
#include "conjure/core/json/document.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The one execution path (docs/design/04_editor.md D4, D6, 3.3, 3.4): the scope of the client's token (D25),
// schema validation, preconditions, the handler, undo recording, revision bump, events and the audit record
// (D26), for every source of commands. While playing the undo stack is
// frozen: a scene edit is executed and not recorded, an ON_DISK command's inverse goes to the play controller,
// which makes one undo entry of them at play.stop (D9, D21). Asynchronous handlers park
// their request and answer through async_reply; resolve_completed() hands the finished responses back once per
// frame and times the stale ones out. An asynchronous command that changes the scene (ASYNC | MUTATES, code sweep
// F736) is recorded, dirties the scene, bumps the revision and emits scene.changed when it completes, not when it
// is dispatched; inside a batch, an undo or redo step or a rollback it must complete inside its handler
// (SYNC_IN_BATCH). Only a request left parked counts toward a client's cap of pending requests (BUSY beyond it):
// one that must complete inside its handler is never refused for it. Main thread only.

namespace conjure::editor {

    class editor_context;

    class CONJURE_API command_dispatcher {
        public:
            static constexpr u32 DEFAULT_MAX_PENDING_PER_CLIENT = 8;
            static constexpr f64 DEFAULT_ASYNC_TIMEOUT_SECONDS = 120.0;

            /// <summary>
            /// What a running editor.batch collects instead of the undo stack. fileCommands runs parallel to
            /// entry.undo: the name of the ON_DISK child that recorded the pair, "" for a scene edit, so a batch
            /// that ran while playing can hand its file edits to the play controller (D21). touched holds the guids
            /// of the entities its scene edits named, for the play controller's markers (04_editor.md 3.13).
            /// </summary>
            struct batch_state {
                undo_entry entry = {};
                std::vector<std::string> fileCommands = {};
                std::vector<core::uuid> touched = {};
                u32 depth = 0;
                script_removal *removeScript = nullptr;
                // A confirmed Locate or the first drop of a model can include a single file step.
                std::string_view documentFileStep = {};
            };

        private:
            struct pending_request {
                core::json::document id = {};
                std::string command = "";
                core::json::document args = core::json::document::object();    // kept for MUTATES (the replay)
                u64 ticket = 0;
                core::uuid auditId = {};
                u64 coalesceKey = 0;
                bool allowUnrecorded = false;
                command_flags flags = command_flags::NONE;
                u32 clientId = 0;
                f64 deadlineSeconds = 0.0;                      // infinity: exempt_from_timeout
                bool goesFirst = false;                         // see has_pending_first()
            };

            editor_context *mContext = nullptr;
            command_registry *mRegistry = nullptr;
            undo_stack *mUndo = nullptr;
            const core::clock *mClock = nullptr;
            std::vector<pending_request> mPending = {};
            std::vector<protocol_response> mCompleted = {};
            std::optional<protocol_response> mSynchronousResponse = std::nullopt;   // completed inside its handler
            batch_state *mBatch = nullptr;
            u64 mDispatchingTicket = 0;                     // the ASYNC ticket whose handler is running, 0 otherwise
            core::event<const protocol_response &> mOnLocalResponse = {};
            u64 mNextTicket = 1;
            u32 mMaxPendingPerClient = DEFAULT_MAX_PENDING_PER_CLIENT;
            u32 mSuppressRecording = 0;
            u32 mSuppressRevision = 0;                      // > 0 while history.undo / redo apply a step
            bool mProjectLocked = false;                    // while the step around a command owns project.json's lock
            f64 mAsyncTimeoutSeconds = DEFAULT_ASYNC_TIMEOUT_SECONDS;
            std::shared_ptr<const std::vector<core::uuid>> mNotedSelection = {};    // note_scene(); null once changed
            // note_scene() while the scene itself is selected: put_back() knows this empty list by its address.
            std::shared_ptr<const std::vector<core::uuid>> mSceneSelection =
              std::make_shared<const std::vector<core::uuid>>();
            core::event_subscription mSelectionChanged = {};

        public:
            command_dispatcher(editor_context &context, command_registry &registry, undo_stack &undo);
            ~command_dispatcher();

            command_dispatcher(const command_dispatcher &) = delete;
            command_dispatcher &operator=(const command_dispatcher &) = delete;

        public:
            /// <summary>
            /// Validates and executes one request. Returns the response, or nullopt when the command is
            /// asynchronous and will answer through resolve_completed() later. A known command the client's
            /// token does not open (required_access(flags) above what protocol_server::access_of_client
            /// reports) answers UNAUTHORISED with details {required, granted} before its arguments are
            /// validated; the client stays connected. Every request of a transport client, refused ones and
            /// unknown commands included, is handed to protocol_server::record_command once it was
            /// dispatched; so is every child of an editor.batch.
            /// </summary>
            [[nodiscard]] std::optional<protocol_response> dispatch(const protocol_request &request);

            /// <summary>
            /// UI convenience: dispatches from client 0 and returns the result object or the error (the
            /// error's code is the protocol code). An asynchronous command answers through on_local_response;
            /// when such a reply of client 0 fails, complete() also logs a WARN "ui: <command> failed: <message>".
            /// </summary>
            [[nodiscard]] core::result<core::json::document> execute(const command_request &request);

            /// <summary>
            /// Moves the responses of completed and timed-out asynchronous requests into outResponses.
            /// </summary>
            void resolve_completed(std::vector<protocol_response> &outResponses);

            /// <summary>
            /// Drops the pending requests of a disconnected client (CANCELLED, logged) and commits its
            /// open transaction.
            /// </summary>
            void cancel_client(u32 clientId);

            /// <summary>
            /// Invalidate parked agent edits, scene queries and command files before entering a prefab.
            /// Pure frame waits, project jobs and the screenshot service keep their tickets.
            /// </summary>
            void cancel_for_prefab();

            /// <summary>
            /// Completes every pending request with the given error (CANCELLED when the engine restarts or
            /// shuts down); the responses are delivered by the next resolve_completed().
            /// </summary>
            void cancel_all(protocol_error_code code, std::string_view message);

            /// <summary>
            /// Answers a request that was held and is not carried out any more; the next resolve_completed() delivers
            /// it. If it was already accepted, the refusal completes its audit record.
            /// </summary>
            void refuse(const protocol_request &request, protocol_error_code code, std::string_view message);

            /// <summary>
            /// Moves the deadline of every pending request 'seconds' later: time the editor stood still where no
            /// request could complete (a system file dialog the person had open) does not count against their
            /// timeout. The editor's file picker calls it with how long its dialog was up. 0 or less changes nothing.
            /// </summary>
            void extend_deadlines(f64 seconds) noexcept;

            /// <summary>
            /// No timeout answers the parked request any more (called by async_reply): its frame task does, however
            /// long that takes. A ticket that is not pending changes nothing.
            /// </summary>
            void exempt_from_timeout(u64 ticket) noexcept;

            /// <summary>
            /// True while the client has a parked request that no timeout answers. Whoever waits for the client's
            /// requests with a limit of its own must not apply it then.
            /// </summary>
            [[nodiscard]] bool has_request_without_timeout(u32 clientId) const noexcept;

            [[nodiscard]] usize pending_count(u32 clientId) const noexcept;
            [[nodiscard]] usize pending_count() const noexcept {
                return mPending.size();
            }

            /// <summary>
            /// True while an answer is owed to the client: one of its requests is pending, or the response to
            /// one completed and resolve_completed() has not taken it yet.
            /// </summary>
            [[nodiscard]] bool owes_response(u32 clientId) const noexcept;

            /// <summary>
            /// True for a request that can change the open scene, replace it or change the play state: an
            /// editor.exec_file too, whose file may hold any command. An unknown command changes nothing.
            /// </summary>
            [[nodiscard]] bool changes_scene_or_play(const protocol_request &request) const;

            /// <summary>
            /// True while such a request that an action of the person waits for (protocol_request::goesFirst) is still
            /// pending.
            /// </summary>
            [[nodiscard]] bool has_pending_first() const noexcept;

            /// <summary>
            /// Completes a parked request (called by async_reply). A failure of client 0 (the UI, which does not
            /// wait for its answers) is logged as a WARN naming the command.
            /// </summary>
            void complete(u64 ticket, protocol_response response);

            /// <summary>
            /// Completes the parked request of an ASYNC | MUTATES command with its outcome (called by
            /// async_reply::succeed_mutation): records it the way a synchronous mutation is recorded at dispatch,
            /// with the request's args, client and coalesce key (the undo stack, the client's transaction, the
            /// running batch, or the play controller while frozen), marks the scene dirty unless NO_UNDO or
            /// ON_DISK and, outside an undo or redo step, bumps the revision, sets result.revision and emits
            /// scene.changed. A completion inside the handler (a batch child, a replay) is recorded under the state
            /// it runs in.
            /// Asserted: the ticket is pending and its command is MUTATES.
            /// </summary>
            void complete_mutation(u64 ticket, command_outcome outcome);

            /// <summary>
            /// The selection and the unsaved mark as they are, for command_outcome::before. A handler that completes
            /// its reply with succeed_mutation() calls it directly before it changes the scene; for any other command
            /// the dispatcher does. The notes share one copy of the selection until that changes.
            /// </summary>
            [[nodiscard]] scene_note note_scene();

            /// <summary>
            /// True while the ticket is parked and not completed.
            /// </summary>
            [[nodiscard]] bool is_pending(u64 ticket) const noexcept;

            /// <summary>
            /// Whether the parked request of 'ticket' may run without an undo record, as allows_unrecorded() says of
            /// a request at its dispatch: for a command that asks for undo room only once it has waited
            /// (async_reply::allows_unrecorded). False for a ticket that is not parked.
            /// </summary>
            [[nodiscard]] bool pending_allows_unrecorded(u64 ticket) const noexcept;

            /// <summary>
            /// Runs the children of editor.batch (docs 3.4): one undo entry, atomic rollback through the
            /// recorded inverses on a failure. Returns the children's responses; the error of the failing
            /// child with details.failedIndex when atomic. For a paired file step each child gets
            /// its own guard so events from the first write cannot invalidate the second check.
            /// </summary>
            [[nodiscard]] core::result<std::vector<protocol_response>> run_batch(
              const core::json::value &commands,
              std::string_view label,
              bool atomic,
              u32 clientId,
              core::json::document &outDetails,
              file_history_step files = {}
            );

            /// <summary>
            /// Runs one request as a step of an undo entry the caller assembles (play-mode persist at play.stop,
            /// 04_editor.md 3.13): it runs like an editor.batch child (validation, preconditions, revision and
            /// scene.changed), and its undo pair is appended to 'entry' instead of reaching the undo stack or a
            /// transaction. Returns the result, or the request's error with nothing appended. INVALID_ARGS inside a
            /// running batch and for a command that may not run inside one (NOT_IN_BATCH, ASYNC).
            /// </summary>
            [[nodiscard]] core::result<core::json::document> run_step(
              const command_request &request,
              undo_entry &entry
            );

            /// <summary>
            /// Run one child of a batch whose next request uses this one's result (placing a dropped asset).
            /// Preserves the play markers as well as the inverses. On failure, use rollback_steps on batch.entry.
            /// </summary>
            [[nodiscard]] core::result<core::json::document> run_step(
              const command_request &request,
              batch_state &batch
            );

            /// <summary>
            /// Finish a successful batch as one history entry, in the open transaction or in Play as applicable.
            /// </summary>
            void commit_steps(batch_state batch);

            /// <summary>
            /// Takes back the steps of 'entry' from index 'first' on, newest first: their inverses run without being
            /// recorded (a failure is logged), and the pairs leave the entry. The rollback of a run_step() sequence.
            /// </summary>
            void rollback_steps(undo_entry &entry, usize first);

            /// <summary>
            /// Dispatches recorded inverses or replays with undo recording suppressed (history.undo/redo). The
            /// commands neither bump the revision nor emit scene.changed: the history command does both once per
            /// step. outUnchanged reports a failure after which everything is as it was, so that the step can be tried
            /// again: the failing command changed nothing, and what the step had done before it was taken back with
            /// 'replays', the other direction of the same step (a request for each inverse).
            /// </summary>
            [[nodiscard]] core::result<void> dispatch_inverses(
              std::span<const command_inverse> inverses,
              u32 clientId,
              bool *outUnchanged = nullptr,
              std::span<const command_request> replays = {}
            );

            /// <summary>
            /// Dispatches, newest first, the inverses of an entry whose steps do not depend on each other
            /// (undo_entry::independent): one that fails does not stop the rest. Returns the message of each that left
            /// something behind; an asset that is gone already (ASSET_NOT_FOUND) leaves nothing. Recording and revision
            /// follow dispatch_inverses. For a handler recovering a failed write, outSkipped reports whether
            /// a guard declined any inverse, even if the file and its record had already disappeared.
            /// </summary>
            [[nodiscard]] std::vector<std::string> dispatch_independent_inverses(
              std::span<const command_inverse> inverses,
              u32 clientId,
              bool *outSkipped = nullptr
            );

            /// <summary>
            /// Replays the commands forwards. Recording, revision and outUnchanged follow dispatch_inverses, with
            /// 'inverses' to take back a step that fails halfway.
            /// </summary>
            [[nodiscard]] core::result<void> dispatch_replays(
              std::span<const command_request> replays,
              u32 clientId,
              bool *outUnchanged = nullptr,
              std::span<const command_inverse> inverses = {}
            );

            /// <summary>
            /// The most requests one client may leave parked. An ASYNC request beyond it answers BUSY, except one
            /// that must complete inside its handler (requires_synchronous_completion()), which cannot stay parked
            /// and is never refused. A SYNC_IN_BATCH request may also finish inside its handler elsewhere (a prefab
            /// that is already loaded), so it is counted only when its handler leaves it parked: the dispatcher
            /// answers BUSY then and drops its reply, and the handler checks exceeds_pending_limit() before it
            /// starts waiting, so it can refuse with nothing changed.
            /// </summary>
            void set_max_pending_per_client(u32 count) noexcept {
                mMaxPendingPerClient = count;
            }

            [[nodiscard]] u32 max_pending_per_client() const noexcept {
                return mMaxPendingPerClient;
            }

            /// <summary>
            /// True when the client has more parked requests than max_pending_per_client(). Inside an ASYNC
            /// handler the request being dispatched is parked already and counts.
            /// </summary>
            [[nodiscard]] bool exceeds_pending_limit(u32 clientId) const noexcept {
                return pending_count(clientId) > mMaxPendingPerClient;
            }

            void set_async_timeout_seconds(f64 seconds) noexcept {
                mAsyncTimeoutSeconds = seconds;
            }

            [[nodiscard]] f64 async_timeout_seconds() const noexcept {
                return mAsyncTimeoutSeconds;
            }

            /// <summary>
            /// The clock deadlines are measured with (the engine's clock by default).
            /// </summary>
            void set_clock(const core::clock *clock) noexcept {
                mClock = clock;
            }

            /// <summary>
            /// True while a batch runs (nested batches are refused).
            /// </summary>
            [[nodiscard]] bool in_batch() const noexcept {
                return mBatch != nullptr;
            }

            /// <summary>
            /// True while history.undo / redo or a batch rollback dispatch recorded inverses and replays. Handlers
            /// use it to accept values a client may not send but an earlier state legitimately held (a legacy
            /// entity name restored by undo).
            /// </summary>
            [[nodiscard]] bool replaying() const noexcept {
                return mSuppressRecording > 0;
            }

            /// <summary>
            /// True while a request dispatched now must answer before its handler returns: inside a batch (its
            /// children are recorded into one entry and rolled back together), an undo or redo step and a batch
            /// rollback (replaying()). A SYNC_IN_BATCH handler checks it and completes its reply synchronously; an
            /// ASYNC handler that does not is answered with INTERNAL and its reply is dropped.
            /// </summary>
            [[nodiscard]] bool requires_synchronous_completion() const noexcept {
                return mBatch != nullptr || mSuppressRecording > 0;
            }

            /// <summary>
            /// Responses of asynchronous commands issued by client 0 (the UI).
            /// </summary>
            [[nodiscard]] core::event<const protocol_response &> &on_local_response() noexcept {
                return mOnLocalResponse;
            }

            /// <summary>
            /// For a handler that knows how large its undo record will be before it changes anything: RECORDED when an
            /// empty history could hold it; UNRECORDED when it could not and the request allows that, the handler then
            /// builds no record (support::mark_unrecorded); otherwise UNDO_TOO_LARGE with invocation.errorDetails
            /// filled. RECORDED for a step of undo, redo or a rollback, whose record nobody keeps. A handler that does
            /// not ask is checked by the dispatcher afterwards, which takes the change back.
            /// </summary>
            [[nodiscard]] core::result<undo_keeping> reserve_undo(
              command_invocation &invocation,
              std::string_view label,
              const undo_size &size
            );

            /// <summary>
            /// The same answers, RECORDED excepted, for files of 'bytes' that can be kept nowhere: the undo folder
            /// refused them ('cause') and they are too large for the memory of an undo step.
            /// </summary>
            [[nodiscard]] core::result<undo_keeping> refuse_undo_files(
              command_invocation &invocation,
              std::string_view label,
              u64 bytes,
              std::string_view cause
            );

        private:
            struct undo_excess;                             // which limit an undo record passes, and by how much
            struct step_failure;                            // why a command of an undo or redo step failed

            // The commands of one undo ('undo') or redo step. When one fails, what ran before it is taken back with the
            // 'opposites': the request of the other direction for each of 'requests', or none.
            template<typename Request, typename Opposite>
            [[nodiscard]] core::result<void> dispatch_step(
              std::span<const Request> requests,
              std::span<const Opposite> opposites,
              bool undo,
              u32 clientId,
              bool *outUnchanged
            );

            [[nodiscard]] std::optional<protocol_response> dispatch_internal(
              const protocol_request &request,
              file_history_step files = {},
              core::json::value heldArgs = {}
            );

            /// <summary>
            /// True when this request may run without an undo record: it is neither a child of a batch, which promises
            /// a rollback, nor a step of undo, redo or a rollback, which keeps no record, and it carries
            /// allowUnrecorded, or comes from the UI of a window whose user turned the question off
            /// (editor_user_settings::warnUnrecorded) and does not delete (command_flags::DELETES).
            /// </summary>
            [[nodiscard]] bool allows_unrecorded(const protocol_request &request) const noexcept;

            /// <summary>
            /// Hands a request of the UI (client 0) that was refused as too large to undo, and that allowUnrecorded
            /// would let run, to the window's question (editor_context::raise_unrecorded_prompt). 'response' is asked
            /// when the question took it.
            /// </summary>
            void offer_unrecorded(const protocol_request &request, protocol_response &response);

            /// <summary>
            /// Records a synchronous answer or finishes the link of a held request. A parked reply owns its link.
            /// </summary>
            void record(const protocol_request &request, const std::optional<protocol_response> &response) const;

            /// <summary>
            /// True for a command that is meant for the scene its sender knew: it changes, writes, closes or plays it
            /// or moves its undo history. True for an editor.batch that has one.
            /// </summary>
            [[nodiscard]] bool acts_on_scene(const command_descriptor &descriptor, const core::json::value &args) const;
            [[nodiscard]] std::optional<protocol_error_code> check_preconditions(
              const command_descriptor &descriptor,
              core::json::document &details
            ) const;
            [[nodiscard]] undo_excess excess_of(const undo_size &size) const;
            [[nodiscard]] core::error too_large(
              std::string_view label,
              const undo_excess &excess,
              core::json::document &outDetails
            ) const;
            [[nodiscard]] core::result<undo_keeping> refuse_undo(
              command_invocation &invocation,
              std::string_view label,
              const undo_excess &excess
            ) const;

            /// <summary>
            /// Takes back a change whose undo record turned out too large, through its own inverse, and answers
            /// UNDO_TOO_LARGE. When the inverse fails the change stands: INTERNAL, and the history starts new.
            /// </summary>
            [[nodiscard]] protocol_response put_back(
              command_flags flags,
              const protocol_request &request,
              const command_outcome &outcome,
              const undo_excess &excess
            );
            void record_outcome(command_flags flags, const protocol_request &request, command_outcome &outcome);

            [[nodiscard]] protocol_response conclude_mutation(
              command_flags flags,
              const protocol_request &request,
              command_outcome &outcome
            );
            [[nodiscard]] protocol_response announce_mutation(
              const protocol_request &request,
              std::string_view label,
              core::json::document result
            );
            void keep_play_edits(batch_state &batch);
            void note_touched(const command_outcome &outcome, std::vector<core::uuid> &outTouched) const;
            [[nodiscard]] access_level access_of_client(u32 clientId) const noexcept;
            void finish_audit(core::uuid id, protocol_error_code error) const;
            core::uuid audit(
              const protocol_request &request,
              const std::optional<protocol_response> &response,
              bool batchChild
            ) const;
            [[nodiscard]] f64 now_seconds() const noexcept;
    };
}
