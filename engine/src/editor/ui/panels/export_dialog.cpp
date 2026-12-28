#include "conjure/editor/ui/panels/export_dialog.h"

#include "editor/ui/display_text.h"
#include "editor/ui/ui_common.h"
#include "editor/ui/ui_forms.h"

#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/event_broadcaster.h"
#include "conjure/editor/kit/kit.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/editor/ui/prompt.h"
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
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace conjure::editor::ui {

    namespace {
        // The steps' names for a person, in the order they run.
        struct step_title {
            std::string_view name = {};
            std::string_view title = {};
        };

        constexpr std::string_view CHECK_STEP = "check_startup";
        constexpr std::string_view WRITE_STEP = engine::export_pipeline::STEP_NAMES[5];
        constexpr std::array STEP_TITLES = {
            step_title{IMPORT_EXPORT_STEP, "Import the Assets"},
            step_title{engine::export_pipeline::STEP_NAMES[0], "Build the Game Module"},
            step_title{engine::export_pipeline::STEP_NAMES[1], "Prepare the Assets"},
            step_title{engine::export_pipeline::STEP_NAMES[2], "Build the Scripts"},
            step_title{engine::export_pipeline::STEP_NAMES[3], "Copy the Plugins"},
            step_title{engine::export_pipeline::STEP_NAMES[4], "Copy the Player"},
            step_title{WRITE_STEP, "Write the Game Files"},
            step_title{CHECK_STEP, "Check the Game"},
        };

        // What the progress of an export that worked says after its last step.
        constexpr std::string_view DONE_STEP = "done";

        // A log longer than this keeps its end. The Console has all of it.
        constexpr usize MAX_LOG_LINES = 200;

        constexpr std::string_view OTHER_EXPORT_TEXT = "Another export is running. Wait for it, or cancel it.";

        [[nodiscard]] usize order_of(std::string_view step) noexcept {
            const auto found = std::ranges::find(STEP_TITLES, step, &step_title::name);
            return static_cast<usize>(found - STEP_TITLES.begin());
        }

        /// <summary>
        /// A Console line as a step's log shows it, empty for a line that only names a step. A compiler's error names
        /// its file from 'root', the project's folder, on.
        /// </summary>
        [[nodiscard]] string_builder log_text(const console_record &record, const std::filesystem::path &root) {
            constexpr std::string_view PREFIX = "export: ";
            std::string_view text = record.text;
            if (text.starts_with(PREFIX)) {
                text.remove_prefix(PREFIX.size());
                const auto name = text.substr(0, text.find(" ("));
                if (name.size() < text.size() && order_of(name) < STEP_TITLES.size()) {
                    return {};
                }
            }
            std::string line(text);
            string_builder shown = {};
            const auto error = line.find(": error ");
            const bool bad = record.level >= core::log_level::ERR || error != std::string::npos;
            if (error != std::string::npos) {
                // "<file>(12,4): error CS1002: ; expected [<project file>]"
                if (const auto project = line.rfind(" ["); line.ends_with("proj]") && project > error) {
                    line.resize(project);
                }
                auto file = core::str::replace_all(std::string_view(line).substr(0, error), "\\", "/");
                const auto folder = support::utf8_from_path(root) + "/";
                line.replace(0, error, file.starts_with(folder) ? file.substr(folder.size()) : file);
            } else if (!line.empty()) {
                line.front() = core::str::to_upper(line.front());
            }
            bad ? shown.append_problem(line) :
              record.level >= core::log_level::WARN ? shown.append(line) : shown.append_note(line);
            return shown;
        }

        /// <summary>
        /// An export's error: the step it names, empty for none, and what went wrong.
        /// </summary>
        struct step_failure {
            std::string_view step = {};
            std::string_view cause = {};
        };

        [[nodiscard]] step_failure read_failure(std::string_view message) noexcept {
            constexpr std::string_view STEP = "export step '";
            constexpr std::string_view FAILED = "' failed: ";
            const auto at = message.find(FAILED);
            if (!message.starts_with(STEP) || at == std::string_view::npos) {
                return {.cause = message};
            }
            return {.step = message.substr(STEP.size(), at - STEP.size()), .cause = message.substr(at + FAILED.size())};
        }

        [[nodiscard]] std::string sentence(std::string_view text) {
            std::string line(text.substr(0, text.find('\n')));
            if (!line.empty()) {
                line.front() = core::str::to_upper(line.front());
                if (std::string_view(".!?:").find(line.back()) == std::string_view::npos) {
                    line += '.';
                }
            }
            return line;
        }

        /// <summary>
        /// What stands below the steps of an export that failed in 'step'. A cause too long for it is in the log.
        /// </summary>
        [[nodiscard]] std::string failure_text(std::string_view step, std::string_view cause, bool tool) {
            constexpr usize LONG = 160;
            if (step == engine::export_pipeline::STEP_NAMES[2]) {
                if (tool) {
                    return "The scripts can't be built. The log shows the errors.";
                }
                if (cause.find(".NET SDK") != std::string_view::npos) {
                    return "Building scripts needs the .NET 10 SDK. Install it from Microsoft, then export again.";
                }
            }
            auto line = sentence(cause);
            return step.empty() || line.size() <= LONG ? line : "This step failed. The log shows why.";
        }
    }

    /// <summary>
    /// Shared between the dialog and the callbacks it registers: survives the dialog so a late response
    /// never touches a dead panel.
    /// </summary>
    struct export_dialog::export_state {
        struct told_step {
            std::string name = "";
            u64 logged = 0;         // the Console's last line before the step began
        };

        std::optional<protocol_response> response = std::nullopt;
        export_status status = {};
        std::vector<told_step> told = {};       // not in the window yet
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
        if (!is_open() && !mRunning && !mUnseen) {
            leave_steps();
        }
        if (context.export_cancel_flag() == nullptr) {
            mRefused = false;
        } else if (mState == nullptr) {
            follow_export(context);
        }
        if (!mRunning || mState == nullptr) {
            return;
        }
        take_progress(context);
        if (asks_to_keep()) {
            if (mStep < mSteps.size() && mSteps[mStep].state == step_state::RUNNING) {
                fail_step(mReview->failure->cause);
            }
            if (!is_open()) {
                // Nobody can answer. The steps say why there is no export once the window is open again.
                mReview->keep = false;
                mUnasked = true;
            }
        }
        if (mFollows) {
            if (context.export_cancel_flag() == nullptr) {
                // Its answer went to whoever started it; the steps tell how it ended.
                mFailed = mState->status.step != DONE_STEP;
                mStatus = mFailed ? "The export did not finish. The folder is as it was before."
                                  : "The export is finished.";
                if (mFailed) {
                    fail_step({});
                }
                end_export();
            }
            return;
        }
        if (!mState->response.has_value()) {
            return;
        }
        const protocol_response &response = *mState->response;
        const bool began = mStep < mSteps.size();
        if (response.ok) {
            // A count as people read it: "1 asset, 64 bytes".
            const u64 assets = response.result.root()["assetCount"].as_u64(0);
            const u64 bytes = response.result.root()["bytes"].as_u64(0);
            const auto amount = bytes < 1024 ? std::format("{} {}", bytes, display::noun_for(bytes, "byte", "bytes"))
                                             : core::str::format_short_bytes(bytes);
            mStatus = std::format("Exported {} {}, {}.", assets, display::noun_for(assets, "asset", "assets"), amount);
            // Without a player in the export there was nothing to check.
            std::erase_if(mSteps, [](const step_row &step) { return step.state == step_state::WAITING; });
            for (auto &step : mSteps) {
                step.state = step.state == step_state::FAILED ? step.state : step_state::DONE;
            }
            // What the export says needs attention (a runtime that was not copied, a game folder that cannot start
            // as it is), each under the status line.
            for (const core::json::value warning : response.result.root()["warnings"]) {
                mWarnings.push_back(sentence(warning.as_string("")));
            }
        } else if (const core::json::value held = response.errorDetails.root()["exportedGame"]; held.is_string()) {
            // The command's own words tell an agent which argument to pass; a person gets the question.
            mReplaceFolder = std::string(held.as_string());
            mStatus.clear();
            mShowsSteps = false;
        } else if (response.errorCode == protocol_error_code::CANCELLED && mUnasked) {
            mStatus = failure_text(CHECK_STEP, mReview->failure->cause, false);
            mFailed = true;
        } else if (response.errorCode == protocol_error_code::CANCELLED) {
            mStatus = "Export cancelled. The folder is as it was before.";
            mShowsSteps = false;
        } else if (response.errorCode == protocol_error_code::BUSY) {
            // The command's own words name a command.
            mStatus = OTHER_EXPORT_TEXT;
            mFailed = true;
            mRefused = true;
            mShowsSteps = false;
        } else {
            const auto [failedStep, cause] = read_failure(response.errorMessage);
            const bool tool = cause.find("' exited with ") != std::string_view::npos;
            if (began && std::ranges::find(mSteps, failedStep, &step_row::name) != mSteps.end()) {
                // The step the error names, which need not be the last one that was told.
                begin_step(failedStep);
            }
            mStatus = failure_text(began ? std::string_view(mSteps[mStep].name) : std::string_view(), cause, tool);
            mFailed = true;
            mShowsSteps = began;
            if (began) {
                // A tool's own errors are in the log already.
                const bool told = tool && std::ranges::any_of(mSteps[mStep].log, &string_builder::has_problem);
                fail_step(told ? std::string_view() : tool ? cause.substr(0, cause.find(": ")) : cause);
            }
        }
        end_export();
    }

    void export_dialog::end_export() {
        if (!asks_to_replace()) {
            mReview.reset();
        }
        mStopping.reset();
        release_callbacks();
        // A client's export has told the client how it ended.
        mUnseen = mShowsSteps && !mFollows;
        mWaiting = false;
        mRunning = false;
        mFollows = false;
        mState.reset();
        mContext = nullptr;
    }

    void export_dialog::leave_steps() {
        if (std::exchange(mShowsSteps, false)) {
            mSteps.clear();
            mStatus.clear();
            mWarnings.clear();
            mFailed = false;
        }
    }

    bool export_dialog::asks_to_keep() const noexcept {
        return !mFollows && mRunning && mReview && mReview->failure && !mReview->keep.has_value();
    }

    void export_dialog::take_progress(editor_context &context) {
        for (const auto &told : std::exchange(mState->told, {})) {
            take_log(context, told.logged);
            begin_step(told.name);
        }
        take_log(context, context.console().last_seq());
        const export_status &status = mState->status;
        mWaiting = !status.waitingFor.empty();
        mStatus = status.waitingFor;
        if (!context.last_export_status().directory.empty()) {
            mDestination = context.last_export_status().directory;
        }
    }

    void export_dialog::take_log(editor_context &context, u64 last) {
        if (last <= mLogged) {
            return;
        }
        const auto root = context.has_project() ? context.project()->root_directory() : std::filesystem::path();
        const auto count = static_cast<usize>(last - mLogged);
        for (const auto &record : context.console().read({.sinceSeq = mLogged, .limit = count})) {
            if (record.seq > last) {
                break;
            }
            if (mStep >= mSteps.size()) {
                continue;
            }
            auto &step = mSteps[mStep];
            auto line = log_text(record, root);
            // A build repeats its errors at the end.
            const bool repeated = line.has_problem() &&
              std::ranges::find(step.log, line.text(), &string_builder::text) != step.log.end();
            if (!line.empty() && !repeated) {
                step.log.push_back(std::move(line));
            }
            if (step.log.size() > MAX_LOG_LINES) {
                step.log.erase(step.log.begin());
            }
        }
        mLogged = last;
    }

    void export_dialog::begin_step(std::string_view name) {
        if (mStep < mSteps.size() && mSteps[mStep].name == name) {
            return;
        }
        auto row = std::ranges::find(mSteps, name, &step_row::name);
        const bool listed = row != mSteps.end();
        if (!listed) {
            const auto after = [](const step_row &step) { return order_of(step.name); };
            row = std::ranges::upper_bound(mSteps, order_of(name), {}, after);
            // The pipeline names every step, also one without work for this project. Those are not in the list, and
            // what they log goes to the next one.
            if (name == IMPORT_EXPORT_STEP || name == CHECK_STEP) {
                row = mSteps.insert(row, {.name = std::string(name)});
            }
        }
        for (auto step = mSteps.begin(); step != row; ++step) {
            if (step->state == step_state::RUNNING) {
                step->open = false;
            }
            // A failed check of an export that is kept stays one.
            const bool passed = step->state == step_state::WAITING && name != DONE_STEP;
            if (step->state == step_state::RUNNING || passed) {
                step->state = step_state::DONE;
            }
        }
        if (row != mSteps.end() && row->name == name) {
            // The files are written on after the check of the game, which stands below.
            for (auto step = std::next(row); step != mSteps.end(); ++step) {
                if (step->state == step_state::RUNNING) {
                    step->state = step_state::DONE;
                    step->open = false;
                }
            }
        }
        if (row != mSteps.end()) {
            const bool begins = listed || row->name == name;
            row->state = begins ? step_state::RUNNING : row->state;
            mStep = static_cast<usize>(row - mSteps.begin());
        }
    }

    void export_dialog::fail_step(std::string_view cause) {
        if (mStep >= mSteps.size()) {
            return;
        }
        auto &step = mSteps[mStep];
        step.state = step_state::FAILED;
        step.open = true;
        const std::string said(cause);
        if (!said.empty() && std::ranges::find(step.log, said, &string_builder::text) == step.log.end()) {
            string_builder line = {};
            step.log.push_back(std::move(line.append_problem(cause)));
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
        if (mShowsSteps) {
            draw_steps(context);
            mUnseen = false;
        } else {
            kit::prompt_heading("export_heading", "Export Your Game");
            draw_form(context);
        }
        // A failure is a problem, BODY in the error colour (3.16.12), what the export waits for a warning; the outcome,
        // a cancelled export among them, is a hint.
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
    }

    void export_dialog::draw_steps(editor_context &context) {
        kit::prompt_heading("export_heading", mRunning ? "Exporting" : mFailed ? "Export Failed" : "Export Finished");
        prompt lines = {};
        lines.add_path_line("Destination:", mDestination);
        for (auto &step : mSteps) {
            prompt_step shown = {.state = step.state, .log = step.log, .open = step.open};
            const usize place = order_of(step.name);
            shown.name = place < STEP_TITLES.size() ? STEP_TITLES[place].title : std::string_view(step.name);
            if (step.name == IMPORT_EXPORT_STEP && step.state == step_state::RUNNING) {
                const auto imports = context.imports().progress();
                shown.total = imports.total;
                shown.done = imports.total - std::min(imports.remaining, imports.total);
            }
            lines.add_step(std::move(shown), [&step](bool open) { step.open = open; });
        }
        lines.draw_lines();
        if (asks_to_keep()) {
            support::problem_line(
              mReview->failure->status == "timedOut" ? "The game didn't start in time."
                                                     : "The game stopped with an error when it started."
            );
            support::hint_line(
              context.replacing_export() ? "Keep this export? It replaces the earlier one." : "Keep this export?"
            );
        }
    }

    void export_dialog::draw_buttons(editor_context &context) {
        struct choice {
            std::string_view key = {};
            kit::button_props props = {};
        };
        constexpr auto MAIN = kit::button_look::PRIMARY;
        const bool keeps = asks_to_keep();
        // The last one is what Escape presses.
        std::vector<choice> choices = {};
        if (keeps && context.replacing_export()) {
            // Only a kept export that takes an earlier one's place loses something.
            choices.push_back({KEEP_KEY, {.label = "Keep", .emphasis = kit::tone::ERR}});
        } else if (keeps) {
            choices.push_back({KEEP_KEY, {.label = "Keep", .look = MAIN}});
        } else if (!mRunning && !mShowsSteps) {
            choices.push_back({EXPORT_KEY, {.label = "Export", .look = MAIN}});
        } else if (!mRunning && mFailed) {
            choices.push_back({BACK_KEY, {.label = "Back"}});
        }
        choices.push_back(
          keeps ? choice{DISCARD_KEY, {.label = "Discard"}} :
          mRunning || !mShowsSteps ? choice{CANCEL_KEY, {.label = "Cancel"}} : choice{CLOSE_KEY, {.label = "Close"}}
        );
        const kit::kit_context &kit = kit::require_kit();
        const math::vec2 cursor = kit::layout_cursor();
        f32 right = cursor.x + kit::available_width();
        std::string_view pressed = {};
        for (usize i = choices.size(); i-- > 0;) {
            const auto &item = choices[i];
            const math::vec2 size = kit::measure(item.props, kit.metrics(), kit.tokens());
            const auto place = kit::rect::at({right - size.x, cursor.y}, size);
            right = place.min.x - kit.tokens().px(kit::metric::GAP_ROW);
            std::optional<kit::layout_guard> guard = {};
            if (i != 0) {
                guard.emplace();
            }
            if (kit::button(item.key, item.props, place)) {
                pressed = item.key;
            }
        }
        const bool escape = kit::window_focused() && !kit::text_input_active() && !kit::any_popup_open() &&
          kit::key_pressed(platform::key::ESCAPE);
        if (pressed.empty() && escape) {
            pressed = choices.back().key;
        }
        if (pressed == EXPORT_KEY) {
            start_export(context);
        } else if (pressed == KEEP_KEY || pressed == DISCARD_KEY) {
            mReview->keep = pressed == KEEP_KEY;
        } else if (pressed == BACK_KEY) {
            leave_steps();
        } else if (!pressed.empty() && mRunning) {
            mStopping = context.export_cancel_flag();
        } else if (!pressed.empty()) {
            leave_steps();
            set_open(false);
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
        prompt question("Cancel Export");
        question.add_text_line(
          context.replacing_export() ? "Your previously exported game remains unchanged." :
            "You will need to start a new export later."
        );
        question.add_button("Cancel Export", button_look::DESTRUCTIVE, [&] {
            support::fire_command(context, "project.cancel_export", core::json::document::object());
        });
        question.add_button("Keep Going");
        if (question.draw(dialog)) {
            mStopping.reset();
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
        prompt question("Replace Export");
        string_builder line("There is already a game in ");
        question.add_text_line(std::move(line.append_strong(mReplaceFolder).append(".")));
        question.add_text_line("The old one stays if the export fails.");
        bool replace = false;
        question.add_button("Replace", button_look::DESTRUCTIVE, [&] { replace = true; });
        question.add_button("Cancel");
        if (!question.draw(dialog)) {
            return;
        }
        mReplaceFolder.clear();
        dialog.close();
        if (replace) {
            send_export(context, true);
        } else {
            mReview.reset();
        }
    }

    void export_dialog::start_export(editor_context &context) {
        const auto *project = context.project();
        const auto directory = support::trim_path_text(mDirectory);
        if (mRunning || asks_to_replace() || project == nullptr || directory.empty()) {
            return;
        }
        const auto backend = mBackend ? static_cast<engine::rhi_backend_choice>(*mBackend)
                                      : project->description().rendering.backend;
        // Freeze all choices across the Replace question. Editing the form cannot redirect that answer.
        mSubmitted = core::json::object({
          {"directory", directory},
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
        show_export(context, false);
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
        take_progress(context);
    }

    void export_dialog::follow_export(editor_context &context) {
        show_export(context, true);
        // It may have told steps already, and what it waits for is told once.
        mState->status = context.last_export_status();
        if (!mState->status.step.empty()) {
            begin_step(mState->status.step);
        }
    }

    void export_dialog::show_export(editor_context &context, bool follows) {
        const std::shared_ptr<export_state> state = std::make_shared<export_state>();
        state->clientId = context.events().register_client([state, &context](const protocol_event &event) {
            if (
              event.name == to_string(
                editor_event::PROGRESS
              ) && event.data.root()["operation"].as_string("") == "project.export"
            ) {
                state->status.step = std::string(event.data.root()["message"].as_string(""));
                state->told.push_back({state->status.step, context.console().last_seq()});
                state->status.waitingFor = std::string(event.data.root()["waitingFor"].as_string(""));
                state->status.fraction = event.data.root()["fraction"].as_f32(0.0f);
            }
        });
        context.events().set_subscriptions(state->clientId, event_bit(editor_event::PROGRESS));
        state->registered = true;
        mRunning = true;
        mFollows = follows;
        mUnasked = false;
        mFailed = false;
        mWaiting = false;
        mWarnings.clear();
        mStatus.clear();
        mShowsSteps = true;
        mSteps.clear();
        const auto submitted = mSubmitted.root();
        if (const auto *project = context.project(); project != nullptr) {
            const auto folder = support::path_from_utf8(submitted["directory"].as_string(""));
            mDestination = follows ? context.last_export_status().directory
                                   : support::utf8_from_path(project->root_directory() / folder);
            // This window's export never builds the game module: it copies the last Distribution build.
            for (const auto name : engine::export_pipeline::steps_with_work(*project, context.modules(), false)) {
                mSteps.push_back({.name = std::string(name)});
            }
        }
        // A client may export without the check. Its row comes when the check begins.
        if (!follows && submitted["checkStartup"].as_bool(false)) {
            mSteps.push_back({.name = std::string(CHECK_STEP)});
        }
        mStep = mSteps.size();
        mLogged = context.console().last_seq();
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
