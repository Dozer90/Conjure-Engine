#include "conjure/editor/ui/panels/export_dialog.h"

#include "editor/ui/display_text.h"
#include "editor/ui/ui_common.h"
#include "editor/ui/ui_forms.h"

#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/event_broadcaster.h"
#include "conjure/editor/kit/kit.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/editor/user_settings.h"

#include "conjure/core/json/value.h"
#include "conjure/core/log.h"
#include "conjure/core/result.h"
#include "conjure/core/string_utils.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/export.h"
#include "conjure/engine/project.h"
#include "conjure/platform/key.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace conjure::editor::ui {

    namespace {
        // What the panel says while each step runs, in the order of export_pipeline::STEP_NAMES.
        constexpr std::array<std::string_view, engine::export_pipeline::STEP_NAMES.size()> STEP_TEXTS = {
          "Building the game's module",
          "Preparing the assets",
          "Building the scripts",
          "Copying the plugins",
          "Copying the player",
          "Finishing the export",
        };

        // What the progress of an export that worked says after its last step.
        constexpr std::string_view DONE_STEP = "done";

        constexpr std::string_view OTHER_EXPORT_TEXT = "Another export is running. Wait for it, or cancel it.";

        /// <summary>
        /// A step's text; for a name that is no step (DONE_STEP), the last step's.
        /// </summary>
        [[nodiscard]] std::string_view step_text(std::string_view step) noexcept {
            if (step == "check_startup") {
                return "Checking the game";
            }
            for (usize index = 0; index < STEP_TEXTS.size(); ++index) {
                if (engine::export_pipeline::STEP_NAMES[index] == step) {
                    return STEP_TEXTS[index];
                }
            }
            return STEP_TEXTS.back();
        }
    }

    /// <summary>
    /// Shared between the dialog and the callbacks it registers: survives the dialog so a late response
    /// never touches a dead panel.
    /// </summary>
    struct export_dialog::export_state {
        std::optional<protocol_response> response = std::nullopt;
        export_status status = {};
        u32 clientId = 0;
        bool registered = false;
    };

    export_dialog::export_dialog() :
        editor_panel("Export", false) {}

    export_dialog::~export_dialog() {
        // Destroyed mid-export (a project.open restart): nothing would ever release the callbacks otherwise.
        release_callbacks();
    }

    void export_dialog::update(editor_context &context) {
        if (!is_open() && mReview && mReview->failure && !mReview->keep.has_value()) {
            mReview->keep = false;
        }
        if (context.export_cancel_flag() == nullptr) {
            mRefused = false;
        } else if (mState == nullptr) {
            follow_export(context);
        }
        if (!mRunning || mState == nullptr) {
            return;
        }
        take_progress();
        if (mFollows) {
            if (context.export_cancel_flag() == nullptr) {
                // Its answer went to whoever started it; the steps tell how it ended.
                const bool isDone = mState->status.step == DONE_STEP;
                mStatus = isDone ? "The export is finished."
                                 : "The export did not finish. The folder is as it was before.";
                end_export();
            }
            return;
        }
        if (!mState->response.has_value()) {
            return;
        }
        const protocol_response &response = *mState->response;
        if (response.ok) {
            // A count as people read it: "1 asset, 64 bytes".
            const u64 assets = response.result.root()["assetCount"].as_u64(0);
            const u64 bytes = response.result.root()["bytes"].as_u64(0);
            const auto amount = bytes < 1024 ? std::format("{} {}", bytes, display::noun_for(bytes, "byte", "bytes"))
                                             : core::str::format_short_bytes(bytes);
            mStatus = std::format(
              "exported {} {}, {} to {}",
              assets,
              display::noun_for(assets, "asset", "assets"),
              amount,
              response.result.root()["directory"].as_string("")
            );
            mProgress = 1.0f;
            if (response.result.root()["startupCheck"]["status"].as_string("") == "passed") {
                mStatus += ". The game started and ran for 60 frames without a window.";
            }
            // What the export says needs attention (a runtime that was not copied, a game folder that cannot start
            // as it is), each under the status line.
            for (const core::json::value warning : response.result.root()["warnings"]) {
                mWarnings.emplace_back(warning.as_string(""));
            }
        } else if (const core::json::value held = response.errorDetails.root()["exportedGame"]; held.is_string()) {
            // The command's own words tell an agent which argument to pass; a person gets the question.
            mReplaceFolder = std::string(held.as_string());
            mStatus.clear();
        } else if (response.errorCode == protocol_error_code::CANCELLED) {
            mStatus = "Export cancelled. The folder is as it was before.";
        } else if (response.errorCode == protocol_error_code::BUSY) {
            // The command's own words name a command.
            mStatus = OTHER_EXPORT_TEXT;
            mFailed = true;
            mRefused = true;
        } else {
            mStatus = std::format("export failed: {} {}", to_string(response.errorCode), response.errorMessage);
            mFailed = true;
        }
        end_export();
    }

    void export_dialog::end_export() {
        if (!asks_to_replace()) {
            mReview.reset();
        }
        mStopping.reset();
        release_callbacks();
        mWaiting = false;
        mRunning = false;
        mFollows = false;
        mState.reset();
        mContext = nullptr;
    }

    void export_dialog::take_progress() {
        const export_status &status = mState->status;
        if (status.step.empty()) {
            return;
        }
        mWaiting = !status.waitingFor.empty();
        mProgress = status.fraction;
        if (status.step == IMPORT_EXPORT_STEP) {
            const assets::deferred_import_progress imports = mContext->imports().progress();
            mStatus = std::format("Importing the assets: {} / {}", imports.total - imports.remaining, imports.total);
            mProgress = static_cast<f32>(imports.total - imports.remaining) /
              static_cast<f32>(std::max(imports.total, 1u));
        } else {
            mStatus = mWaiting ? status.waitingFor : std::string(step_text(status.step));
        }
    }

    void export_dialog::decorate(editor_context &, kit::panel_shell &shell) {
        shell.set_prompt();
    }

    void export_dialog::draw_form(editor_context &context) {
        const engine::project &project = *context.project();
        kit::prompt_form_row("Folder", true);
        // Relative paths and the browser both start at the project's root.
        const std::filesystem::path typed = support::path_from_utf8(support::trim_path_text(mDirectory));
        const std::string start =
          typed.empty() ? std::string() : support::utf8_from_path(project.root_directory() / typed);
        const kit::path_field_props folder = {
          .kind = kit::path_kind::PICK_FOLDER,
          .folder = start,
          .height = kit::field_height::REGULAR,
        };
        (void) kit::path_field(DIRECTORY_KEY, mDirectory, folder);
        kit::prompt_form_row("Name", false);
        (void) kit::text_field(
          NAME_KEY,
          mName,
          {.placeholder = project.game_name(), .height = kit::field_height::REGULAR, .live = true}
        );
        kit::prompt_form_row("Graphics", false);
        static constexpr std::array<std::string_view, 4> BACKENDS = {"Auto", "D3D12", "Vulkan", "Null"};
        usize selected = mBackend.value_or(static_cast<usize>(project.description().rendering.backend));
        const kit::enum_field_props graphics = {.names = BACKENDS, .height = kit::field_height::REGULAR};
        if (kit::enum_field(BACKEND_KEY, selected, graphics).committed) {
            mBackend = selected;
        }
        // The checkboxes stand in the fields' column, their rows as close as the others.
        kit::prompt_form_row("", false);
        if (kit::checkbox(TIMECODE_KEY, {.label = "Append Current Timecode", .checked = mAppendTimecode})) {
            mAppendTimecode = !mAppendTimecode;
        }
        kit::prompt_form_row("", false);
        bool &check = context.user_settings().checkGameStartup;
        if (kit::checkbox(STARTUP_KEY, {.label = "Check Game Startup", .checked = check})) {
            check = !check;
            if (context.keeps_column_widths()) {
                const auto &folderPath = context.user_config_directory();
                const auto saved = update_user_settings(folderPath, [check](editor_user_settings &settings) {
                    settings.checkGameStartup = check;
                });
                if (!saved.has_value() && !folderPath.empty() && !std::exchange(mWarned, true)) {
                    CONJURE_LOG_WARN(
                      LOG_EDITOR,
                      "Could not save Check Game Startup ({}). It lasts this session.",
                      saved.get_error().to_string()
                    );
                }
            }
        }
        const auto &scripts = project.description().scripting;
        if (scripts.enabled && scripts.exportMode == engine::script_export_mode::FRAMEWORK_DEPENDENT) {
            support::hint_line("Players need the .NET 10 Runtime for scripts.");
        }
    }

    void export_dialog::draw_contents(editor_context &context, kit::panel_shell &) {
        if (kit::current() == nullptr) {
            return;
        }
        const kit::stock_canary_scope canary;
        if (context.project() == nullptr) {
            support::hint_line("Open a project to export it.");
            return;
        }
        kit::prompt_heading("export_heading", mRunning ? "Exporting Your Game" : "Export Your Game");
        if (mRunning) {
            const auto &directory = context.last_export_status().directory;
            if (context.export_cancel_flag() != nullptr && !directory.empty()) {
                kit::prompt_facts({{"", directory, true}});
            } else {
                const auto path = context.project()->root_directory() / support::path_from_utf8(mDirectory);
                kit::prompt_facts({{"", support::utf8_from_path(path), true}});
            }
            // As thin as every prompt's bar.
            const math::vec2 bar(kit::available_width(), kit::popup_px(6.0f, kit::require_kit().tokens()));
            kit::progress({.fraction = mProgress}, kit::rect::at(kit::layout_cursor(), bar));
        } else {
            draw_form(context);
        }
        // A failure is a problem, BODY in the error colour (3.16.12), what the export waits for a warning; the progress
        // and the outcome, a cancelled export among them, are hints.
        if (mFailed) {
            support::problem_line(mStatus);
        } else if (mWaiting) {
            support::warning_line(mStatus);
        } else if (!mStatus.empty()) {
            support::hint_line(mStatus);
        }
        if (mRefused && mRunning) {
            support::problem_line(OTHER_EXPORT_TEXT);
        }
        for (const std::string &warning : mWarnings) {
            support::warning_line(warning);
        }
        draw_buttons(context);
        draw_replace_question(context);
        draw_stop_question(context);
        draw_check_question(context.replacing_export());
    }

    void export_dialog::draw_buttons(editor_context &context) {
        const kit::kit_context &kit = kit::require_kit();
        const kit::button_props exports = {.label = "Export", .look = kit::button_look::PRIMARY};
        const kit::button_props cancels = {.label = "Cancel"};
        const math::vec2 cursor = kit::layout_cursor();
        const math::vec2 size = kit::measure(cancels, kit.metrics(), kit.tokens());
        const f32 x = cursor.x + kit::available_width() - size.x;
        const bool idle = !mRunning;
        if (idle) {
            const auto extent = kit::measure(exports, kit.metrics(), kit.tokens());
            const f32 left = x - kit.tokens().px(kit::metric::GAP_ROW) - extent.x;
            const kit::layout_guard guard;
            if (kit::button(EXPORT_KEY, exports, kit::rect::at({left, cursor.y}, extent))) {
                start_export(context);
            }
        }
        const bool escape = kit::window_focused() && !kit::text_input_active() && !kit::any_popup_open() &&
          kit::key_pressed(platform::key::ESCAPE);
        const bool cancel = kit::button(CANCEL_KEY, cancels, kit::rect::at({x, cursor.y}, size));
        if (cancel || escape) {
            if (idle) {
                set_open(false);
            } else {
                mStopping = context.export_cancel_flag();
            }
        }
    }

    void export_dialog::draw_stop_question(editor_context &context) {
        const auto task = mStopping.lock();
        const bool asking = task && task == context.export_cancel_flag() && !*task;
        // The Escape that asks the question must not answer it.
        if (asking && !kit::any_popup_open() && !kit::key_pressed(platform::key::ESCAPE)) {
            kit::open_popup(STOP_DIALOG_KEY);
        }
        kit::modal_dialog dialog(STOP_DIALOG_KEY);
        if (!dialog.open()) {
            return;
        }
        if (!asking) {
            dialog.close();
            return;
        }
        dialog.headline(
          "Cancel Export?",
          context.replacing_export() ? "Your previously exported game remains unchanged." :
            "You will need to start a new export later."
        );
        const auto answer = dialog.buttons({.confirm = "Cancel Export", .cancel = "Keep Going", .destructive = true});
        if (answer == kit::dialog_choice::CONFIRM) {
            support::fire_command(context, "project.cancel_export", core::json::document::object());
        }
        if (answer != kit::dialog_choice::NONE) {
            mStopping.reset();
            dialog.close();
        }
    }

    void export_dialog::draw_check_question(bool replaces) {
        const bool asking = !mFollows && mRunning && mReview && mReview->failure && !mReview->keep.has_value();
        if (asking && !kit::any_popup_open() && mStopping.expired()) {
            kit::open_popup(CHECK_DIALOG_KEY);
        }
        kit::modal_dialog dialog(CHECK_DIALOG_KEY);
        if (!dialog.open()) {
            return;
        }
        if (!asking) {
            dialog.close();
            return;
        }
        const auto &failure = *mReview->failure;
        const std::string_view reason = failure.status == "timedOut" ? "The game didn't start in time." :
          "The game stopped with an error when it started.";
        dialog.headline(
          "Keep This Export?", std::format("{}{}", reason, replaces ? " Keeping it replaces the earlier one." : "")
        );
        support::warning_line(failure.cause);
        // Only a kept export that takes an earlier one's place loses something.
        const auto answer = dialog.buttons({.confirm = "Keep", .cancel = "Discard", .destructive = replaces});
        if (answer != kit::dialog_choice::NONE) {
            mReview->keep = answer == kit::dialog_choice::CONFIRM;
            dialog.close();
        }
    }

    void export_dialog::draw_replace_question(editor_context &context) {
        if (asks_to_replace() && !kit::is_popup_open(REPLACE_DIALOG_KEY)) {
            kit::open_popup(REPLACE_DIALOG_KEY);
        }
        kit::modal_dialog dialog(REPLACE_DIALOG_KEY);
        if (!dialog.open()) {
            return;
        }
        dialog.headline("Replace the Exported Game?", "The old one stays if the export fails.");
        dialog.facts({{"", mReplaceFolder, true}});
        // Destructive: only a press of the button replaces the game. An Enter meant for something else does nothing, or
        // cancels when the keyboard opened the question.
        switch (dialog.buttons({.confirm = "Replace", .cancel = "Cancel", .destructive = true})) {
            case kit::dialog_choice::CONFIRM:
                mReplaceFolder.clear();
                dialog.close();
                send_export(context, true);
                break;
            case kit::dialog_choice::CANCEL:
                mReplaceFolder.clear();
                mReview.reset();
                dialog.close();
                break;
            case kit::dialog_choice::ALTERNATIVE:
            case kit::dialog_choice::NONE:
                break;
        }
    }

    void export_dialog::start_export(editor_context &context) {
        const auto *project = context.project();
        if (mRunning || asks_to_replace() || project == nullptr || mDirectory.empty()) {
            return;
        }
        const auto backend = mBackend ? static_cast<engine::rhi_backend_choice>(*mBackend)
                                      : project->description().rendering.backend;
        // Freeze all choices across the Replace question. Editing the form cannot redirect that answer.
        mSubmitted = core::json::object({
          {"directory", mDirectory},
          {"name", mName},
          {"appendTimecode", mAppendTimecode},
          {"graphicsBackend", engine::to_string(backend)},
          {"checkStartup", context.user_settings().checkGameStartup},
        });
        mReview = std::make_shared<engine::export_review>();
        send_export(context, false);
    }

    void export_dialog::send_export(editor_context &context, bool replaces) {
        if (mRunning) {
            // Replace, pressed after an agent's export has begun: this one is not started, and the panel says so.
            mRefused = mFollows;
            return;
        }
        if (!context.has_project()) {
            return;
        }
        mReplaceFolder.clear();
        show_export(context);
        const std::shared_ptr<export_state> state = mState;
        context.register_response_sink(state->clientId, [state](const protocol_response &response) {
            state->response = response;
        });
        protocol_request request = {};
        request.id = make_id("export");
        request.command = "project.export";
        request.args = mSubmitted;
        if (replaces) {
            request.args.set("overwrite", true);
        }
        request.clientId = state->clientId;
        context.set_export_review(state->clientId, mReview);
        std::optional<protocol_response> immediate = context.dispatcher().dispatch(request);
        context.set_export_review(0, nullptr);
        if (immediate.has_value()) {
            state->response = std::move(immediate);
        }
        take_progress();
    }

    void export_dialog::follow_export(editor_context &context) {
        show_export(context);
        // It may have told steps already, and what it waits for is told once.
        mState->status = context.last_export_status();
        mFollows = true;
    }

    void export_dialog::show_export(editor_context &context) {
        const std::shared_ptr<export_state> state = std::make_shared<export_state>();
        state->clientId = context.events().register_client([state](const protocol_event &event) {
            if (
              event.name == to_string(
                editor_event::PROGRESS
              ) && event.data.root()["operation"].as_string("") == "project.export"
            ) {
                state->status.step = std::string(event.data.root()["message"].as_string(""));
                state->status.waitingFor = std::string(event.data.root()["waitingFor"].as_string(""));
                state->status.fraction = event.data.root()["fraction"].as_f32(0.0f);
            }
        });
        context.events().set_subscriptions(state->clientId, event_bit(editor_event::PROGRESS));
        state->registered = true;
        mRunning = true;
        mFailed = false;
        mWaiting = false;
        mWarnings.clear();
        mProgress = 0.0f;
        mStatus = STEP_TEXTS.front();
        mState = state;
        mContext = &context;
    }

    void export_dialog::release_callbacks() {
        if (mState == nullptr || !mState->registered || mContext == nullptr) {
            return;
        }
        mContext->unregister_response_sink(mState->clientId);
        mContext->events().unregister_client(mState->clientId);
        mState->registered = false;
    }
}
