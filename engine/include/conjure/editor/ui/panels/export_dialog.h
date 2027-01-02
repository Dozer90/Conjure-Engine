#pragma once

#include "conjure/editor/editor_context.h"
#include "conjure/editor/ui/editor_panel.h"
#include "conjure/editor/ui/prompt.h"

#include "conjure/core/api.h"
#include "conjure/core/clock.h"
#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/types.h"
#include "conjure/engine/engine_config.h"

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The export dialog: the output directory, the project.export command and the progress events it emits. An
// export is always a Distribution export, so there is no configuration to choose (code sweep F650). Each dialog
// owns its export's state; the event client and the sinks it registers are released when the export completes
// or the dialog is destroyed, whichever comes first. It is drawn with the widget kit alone
// (docs/design/04b_editor_widget_kit.md 3.16.11). The form becomes the running export's steps in place, each with what
// it logged. The window keeps one height from the export's first frame to its last. An export that a client of the AI
// protocol started is shown the same way.
// A folder that holds an exported game is replaced only after a question:
// the command refuses it first and names it, and Replace sends the command again with "overwrite".

namespace conjure::editor::ui {

    class include_files;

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
            static constexpr std::string_view LOG_FILE_KEY = "log_file";

            /// <summary>
            /// The kit key of the question whether an exported game may be replaced.
            /// </summary>
            static constexpr std::string_view REPLACE_DIALOG_KEY = "replace_export";
            static constexpr std::string_view STOP_DIALOG_KEY = "stop_export";

        private:
            using backend = engine::rhi_backend_choice;

            // Shared with the callbacks the export registers, so a late callback never touches a dead dialog.
            struct export_state;

            // One or more of the export's steps, which go by one title.
            struct step_row {
                std::string_view title = {};
                step_state state = step_state::WAITING;
                std::vector<string_builder> log = {};
                std::vector<usize> numbers = {};        // of the log's entries, counted from the first it ever had
                usize said = 0;                         // how many it has had
                std::set<std::string> problems = {};    // the warnings and errors it has had, which a build repeats
                usize errors = 0;                       // that a tool told of, also those that left the log
                usize warnings = 0;
                std::map<usize, engine::export_file_hint> files = {};   // keyed by a line's stable number
                f64 seconds = 0.0;                      // how long it ran, not counting the present time
                bool open = false;                      // the output shows; never of two rows at once

                void say(string_builder entry) {
                    log.push_back(std::move(entry));
                    numbers.push_back(said++);
                }

                void forget(usize entry) {
                    files.erase(numbers[entry]);
                    log.erase(log.begin() + static_cast<isize>(entry));
                    numbers.erase(numbers.begin() + static_cast<isize>(entry));
                }
            };

            std::shared_ptr<export_state> mState = nullptr;
            editor_context *mContext = nullptr;         // the context the running export registered with
            std::string mDirectory = "exported/";
            std::string mName = "";
            std::function<std::vector<backend>(const editor_context &)> mPlayerBackends = {};
            std::vector<backend> mTargets = {};
            std::filesystem::path mTargetRoot = {};
            std::optional<backend> mBackend = {};
            std::optional<backend> mSubmittedBackend = {};   // frozen until the answer to Replace
            bool mRefreshTargets = true;
            bool mPlayerChanged = false;
            bool mAppendTimecode = false;
            bool mWarned = false;
            core::json::document mSubmitted = {};
            std::shared_ptr<engine::export_review> mReview = nullptr;
            std::weak_ptr<bool> mStopping = {};        // the one task a Cancel answer may stop
            std::string mStatus = "";
            std::string mReplaceFolder = "";            // the exported game the question is about; empty: no question
            std::vector<step_row> mSteps = {};
            std::unique_ptr<include_files> mFiles{};
            usize mStep = 0;                            // the row that runs or failed; past the end before the first
            usize mMostSteps = 0;                       // the window has room for these, also once rows have gone
            core::stopwatch mStepWatch = {};            // since the running row began
            u64 mLogged = 0;                            // the Console's last line that is in a step's log
            std::filesystem::path mLogFile = {};        // of the export that shows; empty: it has none
            std::string mLogProblem = "";
            bool mShowsSteps = false;                   // from an export's start until the person leaves its outcome
            bool mUnseen = false;                       // the outcome was not drawn yet: closing the window keeps it
            bool mUnasked = false;                      // the startup check failed while the window was closed
            bool mRunning = false;                      // an export runs: this dialog's, or with mFollows a client's
            bool mFollows = false;
            bool mWaiting = false;                      // mStatus says what the person has to do for the export to end
            bool mLeaving = false;                      // the cross in the title was pressed in this frame
            bool mFailed = false;                       // the last export ended in an error: mStatus says which
            bool mStopped = false;                      // somebody cancelled the export whose steps show
            bool mRefused = false;                      // the person's own export did not start: another one runs

        public:
            /// <summary>
            /// Reads the installed player's graphics choices on opening the form and before dispatch.
            /// </summary>
            export_dialog();

            /// <summary>
            /// A host supplying its own project.export provides the graphics choices of the player that command uses.
            /// </summary>
            explicit export_dialog(std::function<std::vector<backend>(const editor_context &)> playerBackends);
            ~export_dialog() override;

        public:
            void update(editor_context &context) override;

            void decorate(editor_context &context, kit::panel_shell &shell) override;

            /// <summary>
            /// Shows the form, or the steps of an export that runs or has ended. Only the initiating window asks
            /// whether to keep an export that failed its startup check.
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
            /// Moves on to the step the last progress events told of. What was logged meanwhile, whether the Console
            /// got it or not, goes to the output of the step it was logged in.
            /// </summary>
            void take_progress(editor_context &context);
            void take_log(editor_context &context, u64 last);
            void take_line(editor_context &context, core::log_level level, std::string_view text, bool own);
            void begin_step(std::string_view name);

            /// <summary>
            /// The status of the export that shows, whatever has begun since; null before its first step.
            /// </summary>
            [[nodiscard]] const export_status *own_status(const editor_context &context) const;

            /// <summary>
            /// The export worked: no step waits or runs any more, and its warnings show.
            /// </summary>
            void finish_steps(editor_context &context);

            /// <summary>
            /// The row stops running, and its output closes.
            /// </summary>
            void end_step(step_row &row, step_state state);

            /// <summary>
            /// The running step failed, or was stopped: its output opens, and its last lines say so and 'cause'.
            /// Nothing comes after them. The first step for an export that ended before it had one.
            /// </summary>
            void fail_step(std::string_view cause);

            /// <summary>
            /// Shows the output of this row alone, or of none.
            /// </summary>
            void open_output(step_row *row);

            /// <summary>
            /// Puts what a finished export says needs attention into the output of the step it came up in, or of the
            /// last one that has not failed, and opens it.
            /// </summary>
            void show_warnings(const std::vector<export_warning> &warnings);

            /// <summary>
            /// True while a failed startup check waits for the person to keep or discard the export.
            /// </summary>
            [[nodiscard]] bool asks_to_keep() const noexcept;

            /// <summary>
            /// The steps, and below them what is no failure of theirs. The buttons after them never move.
            /// </summary>
            void draw_steps(editor_context &context);
            void draw_step_note(editor_context &context, const kit::rect &area);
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
            void draw_log_file_button(editor_context &context);
            void refresh_targets(editor_context &context);
            void draw_form(editor_context &context);
            void draw_stop_question(editor_context &context);
            void send_export(editor_context &context, bool replaces);
            void draw_replace_question(editor_context &context);
            void release_callbacks();
    };
}
