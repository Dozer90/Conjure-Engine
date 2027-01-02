#include "editor/core/commands/command_support.h"
#include "editor/core/prefab_view.h"

#include "conjure/editor/log_category.h"

#include <algorithm>
#include <format>
#include <span>
#include <string>
#include <vector>

// history.* (docs/design/04_editor.md 3.3): undo and redo dispatch the recorded inverses and replays with
// recording suppressed and bump the revision themselves.

namespace conjure::editor::support {

    namespace {
        /// <summary>
        /// The first few of 'messages' in one sentence's list, and how many more there are.
        /// </summary>
        [[nodiscard]] std::string listed(std::span<const std::string> messages) {
            constexpr usize SHOWN = 5;
            std::string list = "";
            for (usize index = 0; index < std::min(messages.size(), SHOWN); ++index) {
                list += (index == 0 ? "" : "; ") + messages[index];
            }
            return messages.size() <= SHOWN ? list : std::format("{}; and {} more", list, messages.size() - SHOWN);
        }

        /// <summary>
        /// 'message' with a full stop, so another sentence can follow it.
        /// </summary>
        [[nodiscard]] std::string as_sentence(std::string_view message) {
            return std::format("{}{}", message, message.ends_with('.') ? "" : ".");
        }

        core::result<command_outcome> apply_history(command_invocation &invocation, bool undo) {
            editor_context &context = invocation.context;
            undo_stack &stack = context.undo();
            CONJURE_TRY_ASSIGN(const u32 count, u32_or(invocation.args, "count", 1));
            if (count == 0) {
                return invalid_args("args.count: expected at least 1");
            }
            const bool countSkipped = bool_or(invocation.args, "countSkipped", false);
            if (stack.frozen()) {
                return core::make_error(
                  protocol_error_code::WRONG_PLAY_STATE,
                  "the undo stack is frozen while playing"
                );
            }
            const std::string_view verb = undo ? "Undo" : "Redo";
            const std::string_view command = undo ? "history.undo" : "history.redo";
            // Ending any client's transaction pushes its entry at the cursor, which would drop what this step moves
            // into the redo tail (D4).
            CONJURE_TRY(require_no_transaction(invocation, command));
            const auto *draft = context.editing_prefab();
            const bool agent = draft && draft->agent;
            if (agent && !draft->agent_can_replay(undo, count)) {
                return core::make_error(protocol_error_code::BUSY, "This step belongs to the editor.");
            }
            core::json::document labels = core::json::document::array();
            core::json::document skipped = core::json::document::array();
            u32 applied = 0;
            u32 remaining = count;
            usize redoDropped = 0;
            std::string dropNote = "";      // what each step left or let go, a sentence a step
            const auto note = [&dropNote](const std::string &sentence) {
                dropNote += (dropNote.empty() ? "" : ". ") + sentence;
            };
            while (remaining != 0) {
                // File-only steps can move the cursor without changing the document (F473).
                if (!context.scene_dirty()) {
                    stack.mark_saved();
                } else if (stack.at_save_point()) {
                    // A change made outside History at this position is still present.
                    stack.forget_save_point();
                }
                const auto entry = stack.begin_replay(undo);
                if (!entry) {
                    break;
                }
                bool unchanged = false;
                std::vector<std::string> stayed = {};
                core::result<void> done = core::result<void>::success();
                if (agent && entry->clientId == 0) {
                    unchanged = true;
                    done = core::make_error(protocol_error_code::BUSY, "The next step belongs to the editor");
                } else if (!undo) {
                    done = context.dispatcher().dispatch_replays(
                      entry->redo, invocation.clientId, &unchanged, entry->undo
                    );
                } else if (entry->independent) {
                    stayed = context.dispatcher().dispatch_independent_inverses(entry->undo, invocation.clientId);
                } else {
                    done = context.dispatcher().dispatch_inverses(
                      entry->undo, invocation.clientId, &unchanged, entry->redo
                    );
                }
                if (!done.has_value()) {
                    const bool isNotNow = unchanged && done.get_error().is(protocol_error_code::BUSY);
                    if (isNotNow) {
                        stack.put_back_step(undo);
                    } else if (unchanged && !stack.keep_failed_step(undo)) {
                        skipped.push_back(std::string_view(entry->label));
                        CONJURE_LOG_WARN(
                          LOG_EDITOR, "{} skipped '{}': {}", command, entry->label, done.get_error().message()
                        );
                        // A panel jump crosses rows. An ordinary undo or redo counts only applied entries.
                        if (countSkipped) {
                            --remaining;
                        }
                        continue;
                    }
                    context.selection().rebuild(context.scene());
                    if (applied != 0 || skipped.root().size() != 0) {
                        invocation.errorDetails.set("applied", applied);
                        invocation.errorDetails.set("labels", labels);
                        invocation.errorDetails.set("skipped", skipped);
                    }
                    if (redoDropped != 0) {
                        invocation.errorDetails.set("redoDropped", redoDropped);
                    }
                    if (!dropNote.empty()) {
                        invocation.errorDetails.set("message", std::string_view(dropNote));
                    }
                    if (isNotNow) {
                        return core::make_error(
                          protocol_error_code::BUSY,
                          std::format("{} {} again when that is done.", as_sentence(done.get_error().message()), verb)
                        );
                    }
                    if (unchanged) {
                        invocation.errorDetails.set("willSkip", true);
                        invocation.errorDetails.set("blockedLabel", std::string_view(entry->label));
                        return core::make_error(
                          static_cast<protocol_error_code>(done.get_error().code()),
                          std::format(
                            "{} {} again to skip '{}' if it still fails.",
                            as_sentence(done.get_error().message()),
                            verb,
                            entry->label
                          )
                        );
                    }
                    stack.discard_at_cursor(undo);
                    CONJURE_LOG_ERROR(LOG_EDITOR, "history.{}: {}", undo ? "undo" : "redo", done.get_error().message());
                    // The commands applied before the failure changed the scene and announced nothing.
                    const u64 failedRevision = context.bump_revision();
                    context.set_scene_dirty(true);
                    context.events().emit(
                      editor_event::SCENE_CHANGED,
                      core::json::object({
                        {"revision", failedRevision},
                        {"label", std::format("{} {} (failed)", verb, entry->label)},
                        {"cmd", command},
                      })
                    );
                    return core::make_error(protocol_error_code::INTERNAL, done.get_error().message());
                }
                labels.push_back(std::string_view(entry->label));
                ++applied;
                --remaining;
                if (!stayed.empty()) {
                    // The rest of the step was taken back. A redo would meet what stayed, so it goes, with the steps
                    // undone before this one.
                    redoDropped += stack.drop_redo_tail();
                    const std::string left = std::format(
                      "'{}' is undone except for what could not be removed: {}. It cannot be redone, so redo starts "
                      "again here",
                      entry->label,
                      listed(stayed)
                    );
                    CONJURE_LOG_WARN(LOG_EDITOR, "Undo: {}.", left);
                    note(left);
                } else if (undo && lacks_redo_files(*entry)) {
                    // Steps undone before this one may need the files it brought, so they go as well.
                    redoDropped += stack.drop_redo_tail();
                    const std::string gone = std::format(
                      "'{}' cannot be redone: a file it brought could not be kept, so redo starts again here",
                      entry->label
                    );
                    CONJURE_LOG_INFO(LOG_EDITOR, "Undo: {}.", gone);
                    note(gone);
                } else if (const usize trimmed = stack.settle_step(undo); trimmed != 0) {
                    redoDropped += trimmed;
                    const std::string gone = undo && !stack.can_redo()
                      ? std::format(
                          "'{}' cannot be redone: its files were too large to keep for redo, so redo starts again here",
                          entry->label
                        )
                      : std::format(
                          "The undo history needed room for the files of '{}', so its last {} can no longer be redone",
                          entry->label,
                          trimmed == 1 ? "step" : std::format("{} steps", trimmed)
                        );
                    CONJURE_LOG_INFO(LOG_EDITOR, "{}: {}.", verb, gone);
                    note(gone);
                }
                // The inverses and replays marked their edits. Only a completed step can return to Save.
                if (stack.at_save_point()) {
                    context.set_scene_dirty(false);
                }
                const u64 revision = context.bump_revision();
                context.events().emit(
                  editor_event::SCENE_CHANGED,
                  core::json::object({
                    {"revision", revision},
                    {"label", std::format("{} {}", verb, entry->label)},
                    {"cmd", command},
                  })
                );
            }
            context.selection().rebuild(context.scene());
            command_outcome outcome = {};
            outcome.result = core::json::object({
              {"applied", applied},
              {"labels", labels},
              {"skipped", skipped},
              {"canUndo", stack.can_undo()},
              {"canRedo", stack.can_redo()},
              {"revision", context.revision()},
              {"redoDropped", redoDropped},
            });
            if (!dropNote.empty()) {
                outcome.result.set("message", std::string_view(dropNote));
            }
            return outcome;
        }

        core::result<command_outcome> history_undo(command_invocation &invocation) {
            return apply_history(invocation, true);
        }

        core::result<command_outcome> history_redo(command_invocation &invocation) {
            return apply_history(invocation, false);
        }

        core::result<command_outcome> history_list(command_invocation &invocation) {
            const undo_stack &stack = invocation.context.undo();
            CONJURE_TRY_ASSIGN(const u32 limit, u32_or(invocation.args, "limit", 100));
            core::json::document entries = core::json::document::array();
            const std::vector<const undo_entry *> all = stack.entries();
            const usize start = all.size() > limit ? all.size() - limit : 0;
            for (usize index = start; index < all.size(); ++index) {
                entries.push_back(core::json::object({
                  {"label", std::string_view(all[index]->label)},
                  {"clientId", all[index]->clientId},
                  {"commands", all[index]->redo.size()},
                  {"bytes", all[index]->byteSize},
                  {"diskBytes", all[index]->diskBytes},
                }));
            }
            command_outcome outcome = {};
            outcome.result = core::json::object({
              {"entries", entries},
              {"cursor", stack.cursor()},
              {"total", all.size()},
              {"canUndo", stack.can_undo()},
              {"canRedo", stack.can_redo()},
            });
            return outcome;
        }

        core::result<command_outcome> history_clear(command_invocation &invocation) {
            undo_stack &stack = invocation.context.undo();
            if (stack.frozen()) {
                // As undo and redo (04b 3.16.12): play.stop pushes what the session kept onto the stack it froze, so
                // the history is left as it was until then.
                return core::make_error(
                  protocol_error_code::WRONG_PLAY_STATE,
                  "the undo stack is frozen while playing"
                );
            }
            CONJURE_TRY(require_no_transaction(invocation, "history.clear"));
            const usize cleared = stack.size();
            stack.start_new();
            if (invocation.context.has_scene()) {
                invocation.context.set_scene_dirty(true);
            }
            command_outcome outcome = {};
            outcome.result = core::json::object({{"cleared", cleared}});
            return outcome;
        }
    }

    void register_history_commands(command_registry &registry) {
        constexpr const char *STEP_ARGS =
          R"({"type":"object","properties":{"count":{"type":"integer","minimum":1},)"
          R"("countSkipped":{"type":"boolean",)"
          R"("description":"A skipped step uses up one of count. Defaults to false."}}})";
        constexpr const char *STEP_RESULT =
          R"({"type":"object","properties":{"applied":{"type":"integer"},"labels":{"type":"array"},)"
          R"("skipped":{"type":"array","items":{"type":"string"}},"redoDropped":{"type":"integer"},)"
          R"("message":{"type":"string"}}})";
        add_command(
          registry,
          make_command(
            "history.undo",
            "Undo",
            "Undoes the most recent entries. A blocked metadata restore reports blockedLabel and willSkip. "
            "A second failure without a history change skips the whole entry. BUSY, for one that has to wait for "
            "script.compile, skips nothing. Results and partial errors "
            "report applied, labels and skipped. With countSkipped, a skipped step uses up one of count. "
            "The undo of dropped files goes on past one it cannot remove (a folder something else wrote into) and the "
            "message names what stayed. That, and an import whose files could not be kept for redo (no room for "
            "them, or deleted outside the editor), drops the redo steps: redoDropped counts them and the message says "
            "so, for each step of count.",
            STEP_ARGS,
            STEP_RESULT,
            command_flags::NOT_IN_BATCH,
            &history_undo
          )
        );
        add_command(
          registry,
          make_command(
            "history.redo",
            "Redo",
            "Redoes the most recently undone entries. A blocked metadata restore or a refused prefab.apply "
            "at the start of an entry reports blockedLabel and willSkip if nothing changed. "
            "A second failure without a history change skips the whole entry. BUSY, for one that has to wait for "
            "script.compile, skips nothing. Results and partial errors "
            "report applied, labels and skipped. With countSkipped, a skipped step uses up one of count.",
            STEP_ARGS,
            STEP_RESULT,
            command_flags::NOT_IN_BATCH,
            &history_redo
          )
        );
        add_command(
          registry,
          make_command(
            "history.list",
            "List History",
            "The undo entries (newest last) and the cursor. bytes is about what an entry takes in memory, diskBytes "
            "what its files take in the project's undo folder.",
            R"({"type":"object","properties":{"limit":{"type":"integer","minimum":1}}})",
            R"({"type":"object","properties":{"entries":{"type":"array"},"cursor":{"type":"integer"}}})",
            command_flags::READ_ONLY,
            &history_list
          )
        );
        add_command(
          registry,
          make_command(
            "history.clear",
            "Clear History",
            "Forgets every undo entry; refused while play freezes the stack.",
            R"({"type":"object"})",
            R"({"type":"object","properties":{"cleared":{"type":"integer"}}})",
            command_flags::NONE,
            &history_clear
          )
        );
    }
}
