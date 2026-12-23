#pragma once

#include "conjure/editor/editor_context.h"
#include "conjure/editor/ui/editor_panel.h"

#include "conjure/core/api.h"
#include "conjure/core/types.h"

#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The export dialog: the output directory, the project.export command and the progress events it emits. An
// export is always a Distribution export, so there is no configuration to choose (code sweep F650). Each dialog
// owns its export's state; the event client and response sink it registers are released when the export completes
// or the dialog is destroyed, whichever comes first. It is drawn with the widget kit alone
// (docs/design/04b_editor_widget_kit.md 3.16.11): the directory field, the Export button, Cancel and a progress bar
// while an export runs, and the status line. An export that a client of the AI protocol started is shown the same way.
// A folder that holds an exported game is replaced only after a question:
// the command refuses it first and names it, and Replace sends the command again with "overwrite".

namespace conjure::editor::ui {

    class CONJURE_API export_dialog final : public editor_panel {
        public:
            /// <summary>
            /// The kit keys of the directory field (its id is kit::field_id of it), of the Export button and of Cancel,
            /// which stands beside it while an export runs.
            /// </summary>
            static constexpr std::string_view DIRECTORY_KEY = "directory";
            static constexpr std::string_view EXPORT_KEY = "export";
            static constexpr std::string_view CANCEL_KEY = "cancel_export";

            /// <summary>
            /// The kit key of the question whether an exported game may be replaced.
            /// </summary>
            static constexpr std::string_view REPLACE_DIALOG_KEY = "replace_export";

        private:
            // Shared with the callbacks the export registers, so a late callback never touches a dead dialog.
            struct export_state;

            std::shared_ptr<export_state> mState = nullptr;
            editor_context *mContext = nullptr;         // the context the running export registered with
            std::string mDirectory = "";
            std::string mStatus = "";
            std::string mReplaceFolder = "";            // the exported game the question is about; empty: no question
            std::string mReplaceDirectory = "";         // what the directory field said when it was found
            std::vector<std::string> mWarnings = {};    // the last export's warnings, each drawn under the status
            f32 mProgress = 0.0f;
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

            /// <summary>
            /// The directory field (DIRECTORY_KEY) and Export (EXPORT_KEY), both disabled while an export runs, then
            /// Cancel (CANCEL_KEY), the progress and what the export does or, in the warning colour, waits for, and
            /// under that, in the error colour, that the person's own export did not start because of it; after
            /// it the status of the last one with each of its warnings under it (in the warning colour); without a
            /// project, a hint alone. While asks_to_replace(), the question over it all: Replace exports again and
            /// replaces the game, Cancel and Escape leave everything as it is.
            /// Drawn with the kit alone: nothing without a current kit context.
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
            /// Shows how far the running export is, as its last progress event said.
            /// </summary>
            void take_progress();

            /// <summary>
            /// Shows an export that something else started, from the step it has reached: its answer goes there, so
            /// the dialog reads the progress events and sees the end in editor_context::export_cancel_flag().
            /// </summary>
            void follow_export(editor_context &context);

            /// <summary>
            /// Listens to the progress events and shows an export at its first step.
            /// </summary>
            void show_export(editor_context &context);
            void end_export();
            void draw_buttons(editor_context &context);
            void send_export(editor_context &context, const std::string &directory, bool replaces);
            void draw_replace_question(editor_context &context);
            void release_callbacks();
    };
}
