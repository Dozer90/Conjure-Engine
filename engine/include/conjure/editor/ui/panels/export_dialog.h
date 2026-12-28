#pragma once

#include "conjure/editor/editor_context.h"
#include "conjure/editor/ui/editor_panel.h"
#include "conjure/editor/ui/prompt.h"

#include "conjure/core/api.h"
#include "conjure/core/json/document.h"
#include "conjure/core/types.h"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The export dialog: the output directory, the project.export command and the progress events it emits. An
// export is always a Distribution export, so there is no configuration to choose (code sweep F650). Each dialog
// owns its export's state; the event client and response sink it registers are released when the export completes
// or the dialog is destroyed, whichever comes first. It is drawn with the widget kit alone
// (docs/design/04b_editor_widget_kit.md 3.16.11). The form becomes the running export's destination and its steps in
// place, each with what it logged. An export that a client of the AI protocol started is shown the same way.
// A folder that holds an exported game is replaced only after a question:
// the command refuses it first and names it, and Replace sends the command again with "overwrite".

namespace conjure::editor::ui {

    class CONJURE_API export_dialog final : public editor_panel {
        public:
            /// <summary>
            /// The form fields and actions. Only Cancel remains while an export runs.
            /// </summary>
            static constexpr std::string_view DIRECTORY_KEY = "directory";
            static constexpr std::string_view NAME_KEY = "name";
            static constexpr std::string_view BACKEND_KEY = "graphics";
            static constexpr std::string_view TIMECODE_KEY = "append_timecode";
            static constexpr std::string_view STARTUP_KEY = "check_startup";
            static constexpr std::string_view EXPORT_KEY = "export";
            static constexpr std::string_view CANCEL_KEY = "cancel_export";
            static constexpr std::string_view BACK_KEY = "back";
            static constexpr std::string_view CLOSE_KEY = "close";
            static constexpr std::string_view KEEP_KEY = "keep";
            static constexpr std::string_view DISCARD_KEY = "discard";

            /// <summary>
            /// The kit key of the question whether an exported game may be replaced.
            /// </summary>
            static constexpr std::string_view REPLACE_DIALOG_KEY = "replace_export";
            static constexpr std::string_view STOP_DIALOG_KEY = "stop_export";

        private:
            // Shared with the callbacks the export registers, so a late callback never touches a dead dialog.
            struct export_state;

            struct step_row {
                std::string name = "";                  // export_pipeline's
                step_state state = step_state::WAITING;
                std::vector<string_builder> log = {};
                bool open = false;
            };

            std::shared_ptr<export_state> mState = nullptr;
            editor_context *mContext = nullptr;         // the context the running export registered with
            std::string mDirectory = "exported/";
            std::string mName = "";
            std::optional<usize> mBackend = {};
            bool mAppendTimecode = false;
            bool mWarned = false;
            core::json::document mSubmitted = {};
            std::shared_ptr<engine::export_review> mReview = nullptr;
            std::weak_ptr<bool> mStopping = {};        // the one task a Cancel answer may stop
            std::string mStatus = "";
            std::string mReplaceFolder = "";            // the exported game the question is about; empty: no question
            std::vector<std::string> mWarnings = {};    // the last export's warnings, each drawn under the status
            std::string mDestination = "";
            std::vector<step_row> mSteps = {};
            usize mStep = 0;                            // the row that runs or failed; past the end before the first
            u64 mLogged = 0;                            // the Console's last line that is in a step's log
            bool mShowsSteps = false;                   // from an export's start until the person leaves its outcome
            bool mUnseen = false;                       // the outcome was not drawn yet: closing the window keeps it
            bool mUnasked = false;                      // the startup check failed while the window was closed
            bool mRunning = false;                      // an export runs: this dialog's, or with mFollows a client's
            bool mFollows = false;
            bool mWaiting = false;                      // mStatus says what the person has to do for the export to end
            bool mFailed = false;                       // the last export ended in an error: mStatus says which
            bool mRefused = false;                      // the person's own export did not start: another one runs

        public:
            export_dialog();
            ~export_dialog() override;

        public:
            void update(editor_context &context) override;

            void decorate(editor_context &context, kit::panel_shell &shell) override;

            /// <summary>
            /// Shows the form, the outcome, or a running export's destination and progress. Only the initiating
            /// window asks whether to keep an export that failed its startup check.
            /// </summary>
            void draw_contents(editor_context &context, kit::panel_shell &shell) override;

            /// <summary>
            /// True while an export runs, whoever started it.
            /// </summary>
            [[nodiscard]] bool is_running() const noexcept {
                return mRunning;
            }

            [[nodiscard]] const std::string &status() const noexcept {
                return mStatus;
            }

            /// <summary>
            /// True when the last export ended in an error (status() says which; it is drawn as a problem, in the
            /// error colour), until the next export starts.
            /// </summary>
            [[nodiscard]] bool failed() const noexcept {
                return mFailed;
            }

            /// <summary>
            /// True while the question is open whether the exported game in the folder may be replaced.
            /// </summary>
            [[nodiscard]] bool asks_to_replace() const noexcept {
                return !mReplaceFolder.empty();
            }

            /// <summary>
            /// Starts the export of the directory field (tests call it directly). When the folder holds an exported
            /// game nothing is written and asks_to_replace() turns true.
            /// </summary>
            void start_export(editor_context &context);

            void set_directory(std::string directory) {
                mDirectory = std::move(directory);
            }

        private:
            /// <summary>
            /// Moves on to the step the last progress events told of. What the Console got meanwhile goes to the log of
            /// the step it was logged in.
            /// </summary>
            void take_progress(editor_context &context);
            void take_log(editor_context &context, u64 last);
            void begin_step(std::string_view name);

            /// <summary>
            /// The running step failed: its log opens and holds 'cause'.
            /// </summary>
            void fail_step(std::string_view cause);

            /// <summary>
            /// True while a failed startup check waits for the person to keep or discard the export.
            /// </summary>
            [[nodiscard]] bool asks_to_keep() const noexcept;
            void draw_steps(editor_context &context);
            void leave_steps();

            /// <summary>
            /// Shows an export that something else started, from the step it has reached: its answer goes there, so
            /// the dialog reads the progress events and sees the end in editor_context::export_cancel_flag().
            /// </summary>
            void follow_export(editor_context &context);

            /// <summary>
            /// Listens to the progress events and shows an export at its first step: this window's own, or one that it
            /// only follows.
            /// </summary>
            void show_export(editor_context &context, bool follows);
            void end_export();
            void draw_buttons(editor_context &context);
            void draw_form(editor_context &context);
            void draw_stop_question(editor_context &context);
            void send_export(editor_context &context, bool replaces);
            void draw_replace_question(editor_context &context);
            void release_callbacks();
    };
}
