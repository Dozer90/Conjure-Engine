#pragma once

#include "conjure/editor/editor_command.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/editor/theme.h"
#include "conjure/editor/ui/theme_applier.h"

#include "conjure/core/event.h"
#include "conjure/core/json/document.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

// The panels' shared helpers that need no ImGui (engine/src/editor/ui): every edit a panel makes goes through the
// dispatcher as a request from client 0 (the local UI), so it is validated, recorded for undo and announced exactly
// like a protocol request. run_command logs a failure as a warning (the Console panel shows it) unless the editor asks
// its user about it instead (protocol_response::asked); a tracked_command hands its answer, refusal or not, to the
// caller that waits for it. Selection, camera and view toggles are UI state
// written directly, not commands.
//
// Nothing here includes ImGui, so every surface held to the kit-only rule of tools/check_style.py
// (docs/design/04b_editor_widget_kit.md 3.16.7) may include it; ui_common.cpp defines it.

namespace conjure::editor::ui::support {

    /// <summary>
    /// Names the settings file and the system's reason for a refused import, without exposing the
    /// temporary file of an atomic write. Other diagnostics pass through unchanged.
    /// </summary>
    [[nodiscard]] std::string import_problem(editor_context &context, std::string_view message);

    /// <summary>
    /// Dispatches a request of the local UI client. A failure is logged (WARN) and returned; one the window now asks
    /// about ("Continue without undo?") is only returned. An asynchronous command that parks answers an empty object.
    /// </summary>
    [[nodiscard]] core::result<core::json::document> run_request(
      editor_context &context,
      const protocol_request &request
    );

    /// <summary>
    /// run_request for a command with these arguments.
    /// </summary>
    [[nodiscard]] core::result<core::json::document> run_command(
      editor_context &context,
      std::string_view name,
      core::json::document args,
      u64 coalesceKey = 0
    );

    /// <summary>
    /// run_command whose outcome the caller does not inspect (the log carries any failure).
    /// </summary>
    void fire_command(editor_context &context, std::string_view name, core::json::document args);

    /// <summary>
    /// play.start from the local UI. While imports the start put off are left it waits for them first: any script may
    /// load any asset. background_imports carries it out, or drops it when the person cancels.
    /// </summary>
    void start_play(editor_context &context);

    // Same waits as ordinary Play. A different view, start object or scene cancels this request.
    void start_play_from_here(editor_context &context);

    /// <summary>
    /// True while a game that plays holds the mouse: it disabled or captured the cursor of the editor's window
    /// (Input.CursorMode), and release_game_cursor() did not take it back.
    /// </summary>
    [[nodiscard]] bool game_holds_cursor(const editor_context &context) noexcept;

    /// <summary>
    /// Shift+F1 and Play > Release Mouse: the mouse is the editor's and the game goes on, until a click on its picture
    /// (game_panel) or the end of the game. Shift+F1 also releases a hidden cursor. A failure is logged (WARN).
    /// </summary>
    void release_game_cursor(editor_context &context);

    /// <summary>
    /// run_command for a caller that reads only whether the command worked: success, or its error (logged as
    /// run_command logs it).
    /// </summary>
    [[nodiscard]] core::result<void> run_status(
      editor_context &context,
      std::string_view name,
      core::json::document args
    );

    /// <summary>
    /// True when 'outcome' succeeded; otherwise its message becomes 'problem' (a dialog's sentence under its fields)
    /// and false is returned, so the dialog stays up with the reason.
    /// </summary>
    [[nodiscard]] bool succeeded(const core::result<void> &outcome, std::string &problem);

    /// <summary>
    /// One command of the local UI (client 0) whose answer a menu or a panel waits for, whether the command answers
    /// at once or parks (ASYNC). command_dispatcher::execute() answers a parked request with an empty object, and
    /// its reply reaches command_dispatcher::on_local_response() frames later as a protocol_response that carries
    /// the request's id but not the command's name; the tracker gives each request an id of its own and keeps the
    /// answer that echoes it. One request at a time, main thread only. Nothing is polled: the answer arrives with
    /// the dispatcher's resolve_completed(). The tracker logs nothing itself (the dispatcher still logs a parked
    /// request of client 0 that fails, command_dispatcher::complete). Its subscription holds the dispatcher's event
    /// weakly: a tracker that outlives its editor keeps waiting and is destroyed safely, and an answer whose tracker
    /// was destroyed first reaches nobody. Its subscription captures its address, so it is neither copied nor
    /// moved.
    /// </summary>
    class tracked_command {
        private:
            core::event_subscription mSubscription = {};                // to on_local_response() while waiting
            std::string mId = "";                                       // the latest request's id, "" before one
            std::optional<protocol_response> mAnswer = std::nullopt;    // the answer take() has not handed out
            bool mWaiting = false;                                      // from a parked request until its answer

        public:
            tracked_command();
            ~tracked_command();

            tracked_command(const tracked_command &) = delete;
            tracked_command &operator=(const tracked_command &) = delete;

            tracked_command(tracked_command &&) = delete;
            tracked_command &operator=(tracked_command &&) = delete;

        public:
            /// <summary>
            /// Dispatches 'name' with 'args' as a protocol_request of client 0 with coalesce key 0 and the string id
            /// "ui-<name>-<n>", n counting the tracked requests of the process from 1; an answer of the previous
            /// request that take() has not handed out is dropped. An answer the dispatcher returns at once (a
            /// synchronous command, a refusal, an asynchronous one that completed inside its handler) is the answer
            /// at once; a parked request leaves the tracker waiting() until the response with its id reaches
            /// on_local_response(). A refused command is a successful start whose answer carries the refusal.
            /// Asserted, and BUSY with nothing dispatched and nothing changed: the tracker is still waiting for an
            /// earlier request.
            /// </summary>
            [[nodiscard]] core::result<void> start(
              editor_context &context,
              std::string_view name,
              core::json::document args
            );

            /// <summary>
            /// The same for a whole request, which gets such an id in place of its own.
            /// </summary>
            [[nodiscard]] core::result<void> start(editor_context &context, protocol_request request);

            /// <summary>
            /// True from the start of a request the dispatcher parked until its answer arrives; false before any
            /// request and once the answer is there, taken or not.
            /// </summary>
            [[nodiscard]] bool waiting() const noexcept {
                return mWaiting;
            }

            /// <summary>
            /// Hands out the answer of the latest request once and forgets it: nullopt while waiting, before any
            /// request and after the answer was taken.
            /// </summary>
            [[nodiscard]] std::optional<protocol_response> take();
    };

    /// <summary>
    /// The coalesce key of a value a panel writes in this frame: one drag's writes of a component share a key (a hash
    /// of the entity guid, the path and kit::drag_of_frame()), so they are one undo step. 0, a step of its own, for
    /// every other edit: a typed value, a choice, a box, a drop.
    /// </summary>
    [[nodiscard]] u64 coalesce_key(std::string_view guid, std::string_view path);

    inline constexpr std::string_view SESSION_CHOICE = "This choice lasts for this session.";

    /// <summary>
    /// A plain error for a panel or the Console. Supply complete opening and closing sentences only where
    /// needed. The reason is the message itself, without the command's or system's error code.
    /// </summary>
    [[nodiscard]] std::string failure_text(
      std::string_view action, std::string_view reason, std::string_view consequence = {}
    );

    /// <summary>
    /// Why a scene couldn't be saved to 'path', in plain words. The temporary file of an atomic write and the
    /// system's error number are left out; the Console has them.
    /// </summary>
    [[nodiscard]] std::string scene_save_problem(
      std::string_view path, const core::error &error, std::string_view consequence = {}
    );

    /// <summary>
    /// The theme the editor shows: the Theme editor's preview while the attached UI layer's theme applier has one,
    /// otherwise the library's active theme (complete and valid either way).
    /// </summary>
    [[nodiscard]] const theme &shown_theme(const editor_context &context) noexcept;

    /// <summary>
    /// The colour roles of shown_theme().
    /// </summary>
    [[nodiscard]] inline const theme_colours &theme_roles(const editor_context &context) noexcept {
        return shown_theme(context).colours;
    }

    /// <summary>
    /// The theme applier of the UI layer registered as the context's UI host (editor_layer::themes()), or nullptr
    /// without one (headless, a workspace drawn on its own).
    /// </summary>
    [[nodiscard]] theme_applier *theme_applier_of(editor_context &context) noexcept;

    /// <summary>
    /// True while an ImGui frame is open on the current context with its font atlas built (kit::frame_is_open):
    /// panels draw nothing otherwise.
    /// </summary>
    [[nodiscard]] bool frame_is_open() noexcept;

    /// <summary>
    /// A path from UTF-8 text, through char8_t (a narrow string is read in the ANSI code page on Windows).
    /// </summary>
    [[nodiscard]] std::filesystem::path path_from_utf8(std::string_view text);

    /// <summary>
    /// A path as UTF-8 text with forward slashes, for labels, fields and command arguments.
    /// </summary>
    [[nodiscard]] std::string utf8_from_path(const std::filesystem::path &path);

    /// <summary>
    /// A path as UTF-8 text with the separators of the system, for a field or a line a person reads, copies and pastes
    /// ("D:\\Games" on Windows, "/home/jo/games" elsewhere).
    /// </summary>
    [[nodiscard]] std::string native_path_text(const std::filesystem::path &path);

    /// <summary>
    /// A path the user typed or pasted, without the white space around it and without one pair of surrounding
    /// double quotes (a path copied from a file manager often carries them).
    /// </summary>
    [[nodiscard]] std::string_view trim_path_text(std::string_view text) noexcept;

    /// <summary>
    /// The name of the GPU adapter the renderer runs on ("Conjure Null Device" on the null device), "" when the
    /// editor has no renderer.
    /// </summary>
    [[nodiscard]] std::string gpu_adapter_name(editor_context &context);

    /// <summary>
    /// The display name of the graphics backend the renderer runs on ("D3D12", "Vulkan", "Null"), "" when the editor
    /// has no renderer.
    /// </summary>
    [[nodiscard]] std::string_view gpu_backend_name(editor_context &context);
}
