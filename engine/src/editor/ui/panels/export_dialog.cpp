#include "conjure/editor/ui/panels/export_dialog.h"

#include "editor/ui/display_text.h"
#include "editor/ui/ui_common.h"
#include "editor/ui/ui_forms.h"

#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/event_broadcaster.h"
#include "conjure/editor/kit/kit.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/protocol/protocol_message.h"

#include "conjure/core/json/value.h"
#include "conjure/engine/project.h"

#include <filesystem>
#include <format>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>

namespace conjure::editor::ui {

    /// <summary>
    /// Shared between the dialog and the callbacks it registers: survives the dialog so a late response
    /// never touches a dead panel.
    /// </summary>
    struct export_dialog::export_state {
        std::optional<protocol_response> response = std::nullopt;
        std::string message = "";
        f32 fraction = 0.0f;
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
        (void) context;
        if (!mRunning || mState == nullptr) {
            return;
        }
        if (!mState->message.empty()) {
            mStatus = mState->message;
            mProgress = mState->fraction;
        }
        if (!mState->response.has_value()) {
            return;
        }
        const protocol_response &response = *mState->response;
        if (response.ok) {
            // A count as people read it: "1 asset, 64 bytes".
            const u64 assets = response.result.root()["assetCount"].as_u64(0);
            const u64 bytes = response.result.root()["bytes"].as_u64(0);
            mStatus = std::format(
              "exported {} {}, {} {} to {}",
              assets,
              display::noun_for(assets, "asset", "assets"),
              bytes,
              display::noun_for(bytes, "byte", "bytes"),
              response.result.root()["directory"].as_string("")
            );
            mProgress = 1.0f;
            // What the export says needs attention (a runtime that was not copied, a game folder that cannot start
            // as it is), each under the status line.
            for (const core::json::value warning : response.result.root()["warnings"]) {
                mWarnings.emplace_back(warning.as_string(""));
            }
        } else if (const core::json::value held = response.errorDetails.root()["exportedGame"]; held.is_string()) {
            // The command's own words tell an agent which argument to pass; a person gets the question.
            mReplaceFolder = std::string(held.as_string());
            mStatus.clear();
        } else {
            mStatus = std::format("export failed: {} {}", to_string(response.errorCode), response.errorMessage);
            mFailed = true;
        }
        release_callbacks();
        mRunning = false;
        mState.reset();
        mContext = nullptr;
    }

    void export_dialog::draw_contents(editor_context &context, kit::panel_shell &shell) {
        (void) shell;
        // The panel's body is drawn with the kit alone (a stock widget here would show the canary, 3.16.7): without
        // a current kit context there is nothing to draw it with.
        if (kit::current() == nullptr) {
            return;
        }
        const kit::stock_canary_scope canary;
        if (!context.has_project()) {
            support::hint_line("Open a project to export it.");
            return;
        }
        if (mDirectory.empty() && context.project() != nullptr) {
            mDirectory = (context.project()->root_directory() / "export").generic_string();
        }
        {
            const kit::disabled_scope running(mRunning);
            kit::label({.text = "Output directory", .role = kit::type_role::BODY, .colour = kit::colour_token::MUTED});
            // project.export takes a relative folder against the project root (as every path argument), so "..."
            // opens where the export would write, not against the editor's working folder.
            const std::filesystem::path typed = support::path_from_utf8(support::trim_path_text(mDirectory));
            const engine::project *project = context.project();
            const std::string start = typed.empty() || project == nullptr ? std::string() :
              support::utf8_from_path(project->root_directory() / typed);
            const kit::path_field_props folder = {
              .kind = kit::path_kind::PICK_FOLDER,
              .folder = start,
              .height = kit::field_height::REGULAR,
            };
            (void) kit::path_field(DIRECTORY_KEY, mDirectory, folder);
            if (kit::button(EXPORT_KEY, {.label = "Export", .look = kit::button_look::PRIMARY})) {
                start_export(context);
            }
        }
        if (mRunning) {
            // The running export's progress across the width left on the line (the kit's passive progress bar); the
            // status line under it says the same in words.
            kit::progress({.fraction = mProgress});
        }
        // A failure is a problem, BODY in the error colour (3.16.12); the progress and the outcome are hints.
        if (mFailed) {
            support::problem_line(mStatus);
        } else if (!mStatus.empty()) {
            support::hint_line(mStatus);
        }
        for (const std::string &warning : mWarnings) {
            support::warning_line(warning);
        }
        draw_replace_question(context);
    }

    void export_dialog::draw_replace_question(editor_context &context) {
        if (asks_to_replace() && !kit::is_popup_open(REPLACE_DIALOG_KEY)) {
            kit::open_popup(REPLACE_DIALOG_KEY);
        }
        kit::modal_dialog dialog(
          REPLACE_DIALOG_KEY,
          {
            .title = "Replace exported game",
            .minWidth = support::DIALOG_WIDTH,
            .note = "Only replaced if export is successful.",
          }
        );
        if (!dialog.open()) {
            return;
        }
        // The folder whole: a label is as wide as its text, so a long path widens the dialog rather than end in an
        // ellipsis.
        const std::string held = std::format("There is already an exported game in '{}'.", mReplaceFolder);
        kit::label({.text = held, .role = kit::type_role::BODY, .colour = kit::colour_token::BODY_TEXT});
        support::paragraph(
          "Are you sure you wish to replace it?",
          kit::type_role::BODY,
          kit::colour_token::BODY_TEXT
        );
        // Destructive: only a press of the button replaces the game. An Enter meant for something else does nothing, or
        // cancels when the keyboard opened the question.
        switch (dialog.buttons({.confirm = "Replace", .cancel = "Cancel", .destructive = true})) {
            case kit::dialog_choice::CONFIRM:
                mReplaceFolder.clear();
                dialog.close();
                send_export(context, mReplaceDirectory, true);
                break;
            case kit::dialog_choice::CANCEL:
                mReplaceFolder.clear();
                dialog.close();
                break;
            case kit::dialog_choice::ALTERNATIVE:
            case kit::dialog_choice::NONE:
                break;
        }
    }

    void export_dialog::start_export(editor_context &context) {
        mReplaceDirectory = mDirectory;
        send_export(context, mDirectory, false);
    }

    void export_dialog::send_export(editor_context &context, const std::string &directory, bool replaces) {
        if (mRunning || directory.empty() || !context.has_project()) {
            return;
        }
        mReplaceFolder.clear();
        std::shared_ptr<export_state> state = std::make_shared<export_state>();
        state->clientId = context.events().register_client([state](const protocol_event &event) {
            if (
              event.name == to_string(
                editor_event::PROGRESS
              ) && event.data.root()["operation"].as_string("") == "project.export"
            ) {
                state->message = std::string(event.data.root()["message"].as_string(""));
                state->fraction = event.data.root()["fraction"].as_f32(0.0f);
            }
        });
        context.events().set_subscriptions(state->clientId, event_bit(editor_event::PROGRESS));
        context.register_response_sink(state->clientId, [state](const protocol_response &response) {
            state->response = response;
        });
        state->registered = true;
        protocol_request request = {};
        request.id = make_id("export");
        request.command = "project.export";
        request.args = core::json::object({{"directory", directory}});
        if (replaces) {
            request.args.set("overwrite", true);
        }
        request.clientId = state->clientId;
        mRunning = true;
        mFailed = false;
        mWarnings.clear();
        mProgress = 0.0f;
        mStatus = "exporting...";
        mState = state;
        mContext = &context;
        std::optional<protocol_response> immediate = context.dispatcher().dispatch(request);
        if (immediate.has_value()) {
            state->response = std::move(immediate);
        }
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
