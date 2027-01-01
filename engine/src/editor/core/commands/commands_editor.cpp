#include "editor/core/commands/command_support.h"

#include "conjure/editor/headless_runner.h"
#include "conjure/editor/play_controller.h"

#include "conjure/core/native_path.h"
#include "conjure/core/string_utils.h"

#include <filesystem>
#include <format>
#include <fstream>
#include <sstream>
#include <system_error>
#include <utility>

// editor.* (docs/design/04_editor.md 3.4, 4.4): the catalogue, the state, batches and transactions, frame
// waits, command files and quitting.

namespace conjure::editor::support {

    namespace {
        /// <summary>
        /// editor.wait_frames: answers once the frame index advanced by the count.
        /// </summary>
        class wait_frames_task final : public frame_task {
            private:
                async_reply mReply = {};
                u64 mTargetFrame = 0;

            public:
                wait_frames_task(async_reply reply, u64 targetFrame) :
                    mReply(reply),
                    mTargetFrame(targetFrame) {}

                ~wait_frames_task() override {
                    if (mReply.is_valid()) {
                        mReply.fail(protocol_error_code::CANCELLED, "editor.wait_frames was dropped before it ended");
                    }
                }

            public:
                bool tick(editor_context &context) override {
                    if (!mReply.is_valid()) {
                        // The request was cancelled (its client disconnected) or timed out: nobody reads the
                        // answer, so the task leaves now instead of ticking until the target frame.
                        return true;
                    }
                    if (context.frame_index() < mTargetFrame) {
                        return false;
                    }
                    mReply.succeed(core::json::object({{"frame", context.frame_index()}}));
                    return true;
                }
        };

        /// <summary>
        /// editor.exec_file: dispatches one request per tick (waiting for asynchronous ones) and answers with
        /// the summary. The file's requests run as a private in-process client whose response sink lives
        /// exactly as long as the task: destroyed early (the engine restarted under project.open, shutdown),
        /// the task unregisters the sink and fails its reply with CANCELLED. Releasing the client cancels it in
        /// the dispatcher, which commits a transaction the file left open and drops its pending requests. A
        /// request that was cancelled (the issuer disconnected) or timed out stops the task on its next tick.
        /// </summary>
        class exec_file_task final : public frame_task {
            private:
                std::vector<protocol_request> mRequests = {};
                async_reply mReply = {};
                std::optional<protocol_response> mCaptured = std::nullopt;
                exec_summary mSummary = {};
                editor_context *mContext = nullptr;         // set with the sink; the context outlives its tasks
                usize mNext = 0;
                std::optional<u64> mWaitingSince = std::nullopt;    // scene_edits() when the file met an export
                std::optional<u64> mChangedScene = std::nullopt;    // for the rest of the file: see protocol_request
                std::optional<scene_moment> mHeldSince = std::nullopt;  // of the editor.exec_file, for its requests
                u32 mClientId = 0;                          // the private client, registered on the first tick
                u32 mIssuer = 0;
                bool mKeepGoing = false;
                bool mWaiting = false;
                bool mSinkInstalled = false;

            public:
                exec_file_task(
                  std::vector<protocol_request> requests,
                  async_reply reply,
                  std::optional<scene_moment> heldSince,
                  u32 issuer,
                  bool keepGoing
                ) :
                    mRequests(std::move(requests)),
                    mReply(reply),
                    mHeldSince(heldSince),
                    mIssuer(issuer),
                    mKeepGoing(keepGoing) {}

                ~exec_file_task() override {
                    release_client();
                    if (mReply.is_valid()) {
                        mReply.fail(protocol_error_code::CANCELLED, "editor.exec_file was dropped before it finished");
                    }
                }

            public:
                bool tick(editor_context &context) override {
                    if (!mReply.is_valid()) {
                        // Cancelled or timed out: nobody reads the summary, so the rest of the file must not run.
                        release_client();
                        return true;
                    }
                    if (!mSinkInstalled) {
                        // The exec client is a fresh in-process client so its asynchronous replies can be
                        // observed here without touching the issuing client's stream.
                        mContext = &context;
                        mClientId = context.events().register_client({});
                        const auto capture = [this](const protocol_response &response) {
                            mCaptured = response;
                        };
                        context.register_response_sink(mClientId, capture, mIssuer);
                        mSinkInstalled = true;
                    }
                    for (u32 budget = 0; budget < 64; ++budget) {
                        if (mWaiting) {
                            if (!mCaptured.has_value()) {
                                if (context.dispatcher().has_request_without_timeout(mClientId)) {
                                    // The file takes as long as the request it waits for (project.export).
                                    mReply.exempt_from_timeout();
                                }
                                return false;
                            }
                            record(*mCaptured);
                            mCaptured.reset();
                            mWaiting = false;
                            if (mSummary.failed > 0 && !mKeepGoing) {
                                return finish(context);
                            }
                        }
                        if (mNext >= mRequests.size()) {
                            return finish(context);
                        }
                        // A project.open (of this file or of a client) is pending: the rest of the file must not run
                        // on the project about to close. The restart after this frame drops the task, which answers
                        // CANCELLED; an open dropped before its restart lets the file go on (code sweep F091).
                        if (context.host() != nullptr && context.host()->has_pending_project_open()) {
                            return false;
                        }
                        if (context.waits_for_export(mRequests[mNext].command)) {
                            // Another client's export: the file goes on once it has ended.
                            mReply.exempt_from_timeout();
                            mWaitingSince = mWaitingSince.value_or(context.scene_edits());
                            mRequests[mNext].waited = true;
                            return false;
                        }
                        if (context.is_dragging()) {
                            const auto *next = context.registry().find(mRequests[mNext].command);
                            if (next != nullptr && waits_for_drag(*next)) {
                                // Keep this line, including a whole batch, until it can run once.
                                mReply.exempt_from_timeout();
                                mWaitingSince = mWaitingSince.value_or(context.scene_edits());
                                return false;
                            }
                        }
                        protocol_request request = mRequests[mNext];
                        ++mNext;
                        if (mWaitingSince.has_value() && *mWaitingSince != context.scene_edits()) {
                            mChangedScene = context.scene_generation();
                        }
                        mWaitingSince.reset();
                        request.changedScene = mChangedScene;
                        request.heldSince = mHeldSince;
                        request.clientId = mClientId;
                        if (context.project() != nullptr) {
                            headless_runner::expand_placeholders(request, context.project()->root_directory());
                        }
                        mCaptured.reset();
                        const scene_moment before = context.moment();
                        const std::optional<protocol_response> response = context.dispatcher().dispatch(request);
                        if (context.is_own_change(request, before)) {
                            mHeldSince.reset();   // the rest of the file is meant for the scene it opened
                        }
                        if (!response.has_value()) {
                            mWaiting = true;
                            if (context.dispatcher().has_request_without_timeout(mClientId)) {
                                // The file's own export: whoever wrote the rest did not know what changes meanwhile.
                                mWaitingSince = context.scene_edits();
                            }
                            return false;
                        }
                        record(*response);
                        if (mSummary.failed > 0 && !mKeepGoing) {
                            return finish(context);
                        }
                    }
                    return false;
                }

            private:
                void record(const protocol_response &response) {
                    mSummary.record(response.ok, mSummary.executed);
                }

                bool finish(editor_context &context) {
                    (void) context;
                    mSummary.exitCode = mSummary.failed == 0 ? 0 : 1;
                    release_client();
                    if (mReply.is_valid()) {
                        mReply.succeed(mSummary.to_json());
                    }
                    return true;
                }

                void release_client() {
                    if (!mSinkInstalled || mContext == nullptr) {
                        return;
                    }
                    mContext->dispatcher().cancel_client(mClientId);
                    mContext->unregister_response_sink(mClientId);
                    mContext->events().unregister_client(mClientId);
                    mSinkInstalled = false;
                }
        };

        core::json::document response_to_json(const protocol_response &response) {
            core::result<core::json::document> parsed = core::json::document::parse(serialise(response));
            if (parsed.has_value()) {
                return std::move(parsed).value();
            }
            return core::json::object({{"ok", response.ok}});
        }

        core::result<command_outcome> editor_schema(command_invocation &invocation) {
            editor_context &context = invocation.context;
            command_outcome outcome = {};
            if (invocation.args.contains("command")) {
                const std::string_view name = string_or(invocation.args, "command", "");
                const command_descriptor *descriptor = context.registry().find(name);
                if (descriptor == nullptr) {
                    return core::make_error(
                      protocol_error_code::UNKNOWN_COMMAND,
                      std::format("unknown command '{}'", name)
                    );
                }
                outcome.result = context.registry().describe(*descriptor);
                return outcome;
            }
            outcome.result = context.registry().describe_all(false);
            return outcome;
        }

        core::result<command_outcome> editor_state(command_invocation &invocation) {
            command_outcome outcome = {};
            outcome.result = invocation.context.describe_state();
            check_scripts(invocation.context).describe(outcome.result);
            return outcome;
        }

        core::result<command_outcome> editor_batch(command_invocation &invocation) {
            editor_context &context = invocation.context;
            const std::string_view label = string_or(invocation.args, "label", "Batch");
            const bool atomic = bool_or(invocation.args, "atomic", true);
            core::result<std::vector<protocol_response>> responses = context.dispatcher().run_batch(
              invocation.args["commands"],
              label,
              atomic,
              invocation.clientId,
              invocation.errorDetails,
              invocation.files
            );
            if (!responses.has_value()) {
                return core::error(responses.get_error());
            }
            core::json::document results = core::json::document::array();
            for (const protocol_response &response : responses.value()) {
                results.push_back(response_to_json(response));
            }
            command_outcome outcome = {};
            outcome.label = std::string(label);
            outcome.result = core::json::object({{"results", results}, {"count", responses.value().size()}});
            return outcome;
        }

        core::result<command_outcome> editor_begin_transaction(command_invocation &invocation) {
            const std::string_view label = string_or(invocation.args, "label", "Transaction");
            CONJURE_TRY(invocation.context.undo().begin_transaction(label, invocation.clientId));
            command_outcome outcome = {};
            outcome.result = core::json::object({{"label", label}});
            return outcome;
        }

        core::result<command_outcome> editor_end_transaction(command_invocation &invocation) {
            CONJURE_TRY(invocation.context.end_transaction(invocation.clientId));
            command_outcome outcome = {};
            outcome.result = core::json::object({{"entries", invocation.context.undo().size()}});
            return outcome;
        }

        core::result<command_outcome> editor_wait_frames(command_invocation &invocation) {
            CONJURE_TRY_ASSIGN(const u32 frames, u32_or(invocation.args, "frames", 1));
            if (frames == 0) {
                return invalid_args("args.frames: expected at least 1");
            }
            const u64 target = invocation.context.frame_index() + frames;
            invocation.context.add_frame_task(std::make_unique<wait_frames_task>(invocation.reply, target));
            return command_outcome{};
        }

        core::result<command_outcome> editor_exec_file(command_invocation &invocation) {
            CONJURE_TRY_ASSIGN(const std::string_view pathText, require_string(invocation.args, "path"));
            const bool keepGoing = bool_or(invocation.args, "keepGoing", false);
            const std::filesystem::path file = project_relative_path(invocation.context, pathText);
            std::error_code probe = {};
            if (!std::filesystem::is_regular_file(core::native_path(file), probe)) {
                return unusable_path(file, "not a regular file");
            }
            std::ifstream input(core::native_path(file), std::ios::binary);
            if (!input.is_open()) {
                return unusable_path(file, "the file cannot be opened");
            }
            std::stringstream buffer = {};
            buffer << input.rdbuf();
            CONJURE_TRY_ASSIGN(
              std::vector<protocol_request> requests,
              headless_runner::parse_command_file(buffer.str())
            );
            invocation.context.add_frame_task(
              std::make_unique<exec_file_task>(
                std::move(requests),
                invocation.reply,
                invocation.heldSince,
                invocation.clientId,
                keepGoing
              )
            );
            return command_outcome{};
        }

        core::result<command_outcome> editor_quit(command_invocation &invocation) {
            editor_context &context = invocation.context;
            if (context.host() == nullptr) {
                return not_available("editor.quit: this session has no process host");
            }
            CONJURE_TRY_ASSIGN(const u32 exitCode, u32_or(invocation.args, "exitCode", 0));
            CONJURE_TRY(require_applied_imports_or_discard(invocation));
            const bool save = bool_or(invocation.args, "saveChanges", false);
            const bool unsaved = context.has_scene() && context.scene_dirty();
            // Unsaved changes are never dropped without being asked to (code sweep F103): saveChanges keeps them,
            // discard drops them, and a scene with no file cannot be kept here.
            if (unsaved && save && context.scene_path().empty()) {
                return invalid_args(
                  "the scene has unsaved changes and no file to save them to: scene.save_as first, or pass discard: "
                  "true instead of saveChanges"
                );
            }
            if (!save) {
                CONJURE_TRY(require_current_discard(invocation));
            }
            if (unsaved && !save && !bool_or(invocation.args, "discard", false)) {
                return invalid_args(
                  "the scene has unsaved changes: pass saveChanges: true to save them first, or discard: true"
                );
            }
            if (save && context.has_scene() && !context.scene_path().empty()) {
                if (!context.play().is_editing()) {
                    // scene.save is an editing-state command (D21): the scene to keep is the edited one, which
                    // the stop restores, with the values pinned during play applied to it (D16). Quitting ends the
                    // play session anyway.
                    CONJURE_TRY(context.play().stop(play_stop_mode::APPLY_PINS));
                }
                if (context.scene_dirty()) {
                    command_request request = {};
                    request.name = "scene.save";
                    request.clientId = invocation.clientId;
                    CONJURE_TRY(context.dispatcher().execute(request));
                }
            }
            context.host()->request_quit(static_cast<int>(exitCode));
            command_outcome outcome = {};
            outcome.result = core::json::object({{"exitCode", exitCode}});
            return outcome;
        }

        core::result<command_outcome> editor_layout_reset(command_invocation &invocation) {
            // UI state, like the selection (D12): nothing in the scene or the project changes, so nothing is
            // recorded for undo and the revision stays. REQUIRES_PROJECT: the start screen has no layout, and the
            // workspace that would take the request is replaced when a project opens.
            editor_ui_host *ui = invocation.context.ui_host();
            if (ui == nullptr) {
                return not_available("editor.layout.reset: no workspace is attached (headless, or no UI layer)");
            }
            ui->request_layout_reset();
            command_outcome outcome = {};
            outcome.result = core::json::document::object();
            return outcome;
        }
    }

    void register_editor_commands(command_registry &registry) {
        add_command(
          registry,
          make_command(
            "editor.schema",
            "Get Command List",
            "The whole command catalogue with argument and result schemas, or one command's descriptor.",
            R"({"type":"object","properties":{"command":{"type":"string"}}})",
            ANY_OBJECT_SCHEMA.data(),
            command_flags::READ_ONLY,
            &editor_schema
          )
        );
        add_command(
          registry,
          make_command(
            "editor.state",
            "Get Editor State",
            "Project, scene, play state, revision, selection, transport, script host, and the count of attached "
            "scripts without a working .NET host or class. When a prefab is open, pass its document number beside "
            "cmd to address that prefab. A batch uses one document for all children.",
            R"({"type":"object"})",
            R"({"type":"object","properties":{"scriptHost":{"type":"string"},"nonRunningScripts":{"type":"integer"}},)"
            R"("additionalProperties":true})",
            command_flags::READ_ONLY,
            &editor_state
          )
        );
        add_command(
          registry,
          make_command(
            "editor.batch",
            "Run Commands in One Step",
            "Runs several commands as one undo entry; atomic batches roll back on the first failure.",
            R"({"type":"object","properties":{"commands":{"type":"array","items":{"type":"object","properties":)"
            R"({"cmd":{"type":"string"},"args":{"type":"object","additionalProperties":true}},"required":["cmd"]}},)"
            R"("label":{"type":"string"},"atomic":{"type":"boolean"}},"required":["commands"]})",
            R"({"type":"object","properties":{"results":{"type":"array"},"count":{"type":"integer"},)"
            R"("revision":{"type":"integer"}}})",
            command_flags::MUTATES | command_flags::NO_UNDO | command_flags::NOT_IN_BATCH,
            &editor_batch
          )
        );
        add_command(
          registry,
          make_command(
            "editor.begin_transaction",
            "Begin Transaction",
            "Groups this client's edits until end_transaction. Another writer splits the group at their edit.",
            R"({"type":"object","properties":{"label":{"type":"string"}}})",
            R"({"type":"object","properties":{"label":{"type":"string"}}})",
            command_flags::NOT_IN_BATCH,
            &editor_begin_transaction
          )
        );
        add_command(
          registry,
          make_command(
            "editor.end_transaction",
            "End Transaction",
            "Closes the client's undo transaction.",
            R"({"type":"object"})",
            R"({"type":"object","properties":{"entries":{"type":"integer"}}})",
            command_flags::NOT_IN_BATCH,
            &editor_end_transaction
          )
        );
        add_command(
          registry,
          make_command(
            "editor.wait_frames",
            "Wait for Frames",
            "Answers once the engine ran the given number of frames.",
            R"({"type":"object","properties":{"frames":{"type":"integer","minimum":1}}})",
            R"({"type":"object","properties":{"frame":{"type":"integer"}}})",
            command_flags::ASYNC | command_flags::READ_ONLY,
            &editor_wait_frames
          )
        );
        add_command(
          registry,
          make_command(
            "editor.exec_file",
            "Run Command File",
            "Runs a command file (JSON array or NDJSON; a relative path is relative to the project root) and "
            "answers with the execution summary.",
            R"({"type":"object","properties":{"path":{"type":"string"},"keepGoing":{"type":"boolean"}},)"
            R"("required":["path"]})",
            R"({"type":"object","properties":{"executed":{"type":"integer"},"succeeded":{"type":"integer"},)"
            R"("failed":{"type":"integer"},"firstFailedIndex":{"type":"integer"},"exitCode":{"type":"integer"}}})",
            command_flags::ASYNC,
            &editor_exec_file
          )
        );
        add_command(
          registry,
          make_command(
            "editor.quit",
            "Quit Editor",
            "Stops the editor process after the current frame, saving the scene first when asked (a play session is "
            "stopped before the save, so the edited scene is written, not the playing one). A scene with unsaved "
            "changes is refused unless saveChanges or discard is true; saveChanges on a scene without a file is "
            "refused (scene.save_as first). Unapplied import settings require discard: true even with saveChanges.",
            R"({"type":"object","properties":{"exitCode":{"type":"integer","minimum":0},)"
            R"("saveChanges":{"type":"boolean"},"discard":{"type":"boolean"}}})",
            R"({"type":"object","properties":{"exitCode":{"type":"integer"}}})",
            command_flags::NOT_IN_BATCH,
            &editor_quit
          )
        );
        add_command(
          registry,
          make_command(
            "editor.layout.reset",
            "Reset Layout",
            "Rebuilds the default docked workspace layout, replacing the project's saved one (PROJECT_NOT_OPEN on the "
            "start screen, NOT_AVAILABLE without a workspace UI, e.g. headless).",
            R"({"type":"object"})",
            R"({"type":"object"})",
            command_flags::REQUIRES_PROJECT,
            &editor_layout_reset
          )
        );
    }
}
