#include "conjure/editor/ui/panels/export_dialog.h"

#include "editor/core/commands/command_support.h"
#include "editor/core/export_log.h"
#include "editor/kit/prompt_box.h"
#include "editor/kit/widget_look.h"
#include "editor/ui/display_text.h"
#include "editor/ui/include_files.h"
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
#include "conjure/core/platform_detect.h"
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
#include <functional>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace conjure::editor::ui {

    namespace {
        constexpr std::string_view CHECK_STEP = "check_startup";

        // The steps in the order they run. The window shows those of one title in one row.
        constexpr std::array STEP_ORDER = {
            engine::export_pipeline::STEP_NAMES[0],
            IMPORT_EXPORT_STEP,
            engine::export_pipeline::STEP_NAMES[1],
            engine::export_pipeline::STEP_NAMES[2],
            engine::export_pipeline::STEP_NAMES[3],
            engine::export_pipeline::STEP_NAMES[4],
            engine::export_pipeline::STEP_NAMES[5],
            CHECK_STEP,
        };

        // What the progress of an export that worked says after its last step.
        constexpr std::string_view DONE_STEP = "done";

        // A log longer than this keeps its end, and its errors. The log file has all of it.
        constexpr usize MAX_LOG_LINES = 200;

        // At 100 %: below the title, and below the steps.
        constexpr f32 TITLE_GAP = 7.0f;
        constexpr f32 STEP_NOTE_GAP = 5.0f;
        constexpr f32 STEP_NOTE_LINE = 18.0f;
        constexpr usize STEP_NOTE_LINES = 2;

        /// <summary>
        /// The heading above the steps, and the buttons below them.
        /// </summary>
        [[nodiscard]] f32 height_around_steps(const kit::token_set &tokens) {
            return kit::popup_px(kit::PROMPT_TITLE_HEIGHT, tokens) + kit::popup_px(TITLE_GAP, tokens) +
              kit::height_of(kit::control_height::REGULAR, tokens);
        }

        /// <summary>
        /// The box of an output, and all that lies between the heading and the buttons: the steps with one output open,
        /// whether one is or not, and the note.
        /// </summary>
        struct steps_layout {
            f32 output = 0.0f;
            f32 height = 0.0f;
        };

        /// <summary>
        /// In a low work area the output gives up the height that is missing. The window scrolls only when that is not
        /// enough.
        /// </summary>
        [[nodiscard]] steps_layout lay_out_steps(usize steps, const kit::token_set &tokens) {
            const f32 note = kit::popup_px(STEP_NOTE_GAP, tokens) +
              kit::popup_px(STEP_NOTE_LINE, tokens) * static_cast<f32>(STEP_NOTE_LINES);
            const f32 room = kit::panel_shell::prompt_room() - height_around_steps(tokens) - note;
            const f32 output = prompt::log_height(steps, room);
            return {output, prompt::steps_height(steps, output) + note};
        }

        constexpr std::string_view OTHER_EXPORT_TEXT = "Another export is running. Wait for it, or cancel it.";

        constexpr std::string_view NO_PLAYER_TEXT = "The player is missing or incomplete. Reinstall Conjure.";
        constexpr std::string_view CHANGED_PLAYER_TEXT = "The player has changed. Choose a new platform target.";

        [[nodiscard]] std::string_view target_label(engine::rhi_backend_choice choice) {
            if (choice == engine::rhi_backend_choice::D3D12) {
                return "Windows (Direct3D 12)";
            }
            return CONJURE_PLATFORM_WINDOWS ? "Windows (Vulkan)" : "Linux (Vulkan)";
        }

        [[nodiscard]] std::string target_key(const editor_user_settings &settings, const std::filesystem::path &root) {
            constexpr std::string_view HOST =
              CONJURE_PLATFORM_WINDOWS ? "windows:" : CONJURE_PLATFORM_LINUX ? "linux:" : "macos:";
            const auto key = std::string(HOST) + support::utf8_from_path(normalise_recent_root(root));
            if (!settings.exportTargets.contains(key)) {
                // As with Recent Projects, another spelling by case can still be the same folder.
                for (const auto &entry : settings.exportTargets) {
                    const std::string_view saved = entry.first;
                    if (core::str::iequals(saved, key) &&
                        same_recent_root(root, support::path_from_utf8(saved.substr(HOST.size())))) {
                        return entry.first;
                    }
                }
            }
            return key;
        }

        // Only a successful local export sets a preference. Removing a vanished option must not drop a newer
        // choice another editor saved while this one was open.
        void remember_target(editor_context &context, const std::string &key, std::string_view choice) {
            auto &settings = context.user_settings();
            const auto previous = settings.exportTargets.find(key);
            const std::string old = previous == settings.exportTargets.end() ? "" : previous->second;
            const auto change = [&](editor_user_settings &current) {
                if (!choice.empty()) {
                    current.exportTargets.insert_or_assign(key, std::string(choice));
                } else {
                    auto &targets = current.exportTargets;
                    if (const auto it = targets.find(key); it != targets.end() && it->second == old) {
                        targets.erase(it);
                    }
                }
            };
            change(settings);
            const auto &folder = context.user_config_directory();
            if (context.keeps_column_widths() && !folder.empty()) {
                const auto saved = update_user_settings(folder, change);
                if (!saved.has_value()) {
                    CONJURE_LOG_WARN(
                      LOG_EDITOR, "{}",
                      support::failure_text(
                        "Couldn't save Platform Target.",
                        saved.get_error().message(),
                        support::SESSION_CHOICE
                      )
                    );
                }
            }
        }

        constexpr std::string_view SAFE_MODE_TEXT =
          "The game can't be exported in Safe Mode: the project's scripts and modules are off.";

        [[nodiscard]] std::string_view export_requirement(bool safeMode, bool folder, bool player, bool chosen) {
            if (safeMode) {
                return SAFE_MODE_TEXT;
            }
            if (!player) {
                return NO_PLAYER_TEXT;
            }
            if (!folder) {
                return chosen ? "Choose an export folder." : "Choose an export folder and a platform target.";
            }
            return chosen ? "" : "Choose a platform target.";
        }

        constexpr std::string_view UNFINISHED_TEXT = "The export did not finish. The folder is as it was before.";

        /// <summary>
        /// True when no step of this title is left once 'step' has begun.
        /// </summary>
        [[nodiscard]] bool ends_before(std::string_view title, std::string_view step) {
            const auto begun = std::ranges::find(STEP_ORDER, step);
            return std::none_of(begun, STEP_ORDER.end(), [&](std::string_view later) {
                return export_step_title(later) == title;
            });
        }

        /// <summary>
        /// Where a compiler's message says that it is one: ": error CS1002:" after the file and the place in it.
        /// </summary>
        struct compiler_mark {
            usize start = 0;
            usize end = 0;
            bool error = false;
        };

        [[nodiscard]] std::optional<compiler_mark> find_compiler_mark(std::string_view line) {
            constexpr std::string_view WARNING = ": warning";
            constexpr std::array<std::string_view, 3> MARKS = {": error", ": fatal error", WARNING};
            std::optional<compiler_mark> found = {};
            for (const auto mark : MARKS) {
                const usize start = line.find(mark);
                if (start == std::string_view::npos || (found && found->start < start)) {
                    continue;
                }
                const auto rest = line.substr(start + mark.size());
                const usize colon = rest.find(':');
                if ((rest.starts_with(' ') || colon == 0) && colon != std::string_view::npos) {
                    found = {start, start + mark.size() + colon + 1, mark != WARNING};
                }
            }
            return found;
        }

        /// <summary>
        /// A line of the log as a step's output shows it: no text for one that only names a step.
        /// </summary>
        struct output_line {
            string_builder text = {};
            core::log_level level = core::log_level::INFO;
            bool compiler = false;
        };

        void append_output(string_builder &line, core::log_level level, std::string_view text) {
            if (level >= core::log_level::ERR) {
                line.append_problem(text);
            } else if (level >= core::log_level::WARN) {
                line.append_warning(text);
            } else {
                line.append_note(text);
            }
        }

        [[nodiscard]] std::string sentence(std::string_view text) {
            std::string line(core::str::trim(text));
            if (!line.empty()) {
                line.front() = core::str::to_upper(line.front());
                if (std::string_view(".!?:").find(line.back()) == std::string_view::npos) {
                    line += '.';
                }
            }
            return line;
        }

        /// <summary>
        /// A warning of the export itself. The line break lets a log break it between words.
        /// </summary>
        [[nodiscard]] string_builder own_warning(std::string_view text) {
            string_builder line = {};
            line.append_warning("\n" + sentence(text));
            return line;
        }

        /// <summary>
        /// What was logged while a step ran. 'own': the export said it, or a tool it ran. A compiler's message names
        /// its file from 'root', the project's folder, on, and what it says stands below.
        /// </summary>
        [[nodiscard]] output_line read_output(
          core::log_level level,
          std::string_view text,
          bool own,
          const std::filesystem::path &root
        ) {
            output_line line = {.level = level};
            const auto name = text.substr(0, text.find(" ("));
            if (own && name.size() < text.size() && !export_step_title(name).empty()) {
                return line;
            }
            const auto mark = find_compiler_mark(text);
            if (!mark) {
                if (own && line.level == core::log_level::WARN) {
                    line.text = own_warning(text);
                    return line;
                }
                std::string shown(text);
                if (!shown.empty()) {
                    shown.front() = core::str::to_upper(shown.front());
                }
                append_output(line.text, line.level, shown);
                return line;
            }
            // "<file>(12,4): error CS1002: ; expected [<project file>]"
            if (const auto project = text.rfind(" ["); text.ends_with("proj]") && project >= mark->end) {
                text = text.substr(0, project);
            }
            auto place = core::str::replace_all(text.substr(0, mark->start), "\\", "/");
            const auto folder = support::utf8_from_path(root) + "/";
            if (place.starts_with(folder)) {
                place.erase(0, folder.size());
            }
            place += text.substr(mark->start, mark->end - mark->start);
            line.compiler = true;
            line.level = mark->error ? core::log_level::ERR : core::log_level::WARN;
            append_output(line.text, line.level, place);
            if (const auto said = core::str::trim(text.substr(mark->end)); !said.empty()) {
                line.text.append_note(std::format("\n   {}", said));
            }
            return line;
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

        /// <summary>
        /// What went wrong when a tool has printed why.
        /// </summary>
        [[nodiscard]] std::string stopped_text(usize errors, usize warnings) {
            std::string text = "Export stopped: ";
            display::append_count(text, errors, "error", "errors");
            if (warnings != 0) {
                text += ", ";
                display::append_count(text, warnings, "warning", "warnings");
            }
            return text + ".";
        }

        /// <summary>
        /// What went wrong in a step whose output has this many errors and warnings of a tool. The end of that output
        /// is in the 'cause' as well, after the first colon.
        /// </summary>
        [[nodiscard]] std::string failure_text(std::string_view cause, usize errors, usize warnings) {
            const bool tool = cause.find("' exited with ") != std::string_view::npos;
            if (tool && errors != 0) {
                return stopped_text(errors, warnings);
            }
            if (!tool && cause.find(".NET SDK") != std::string_view::npos) {
                return "Building scripts needs the .NET 10 SDK. Install it from Microsoft, then export again.";
            }
            return sentence(tool ? cause.substr(0, cause.find(": ")) : cause);
        }
    }

    /// <summary>
    /// Shared between the dialog and the callbacks it registers: survives the dialog so a late response
    /// never touches a dead panel.
    /// </summary>
    struct export_dialog::export_state {
        struct told_item {
            std::string text = "";
            std::optional<core::log_level> level = {};      // of a line the Console doesn't get; none: a step begins
            u64 logged = 0;                                 // the Console's last line before it
        };

        std::optional<protocol_response> response = std::nullopt;
        std::optional<u64> number = {};         // export_status::number; none until the export tells of its first step
        export_status status = {};
        std::vector<told_item> told = {};       // not in the window yet
        u32 clientId = 0;
        bool registered = false;
    };

    export_dialog::export_dialog() :
        export_dialog([](const editor_context &context) {
            if constexpr (CONJURE_PLATFORM_MACOS == 1) {
                return std::vector<backend>{};
            } else {
                return editor::support::player_backends(editor::support::player_directory(context));
            }
        }) {}

    export_dialog::export_dialog(std::function<std::vector<backend>(const editor_context &)> playerBackends) :
        editor_panel("Export", false),
        mPlayerBackends(std::move(playerBackends)),
        mFiles(std::make_unique<include_files>()) {}

    export_dialog::~export_dialog() {
        // Destroyed mid-export (a project.open restart): nothing would ever release the callbacks otherwise.
        release_callbacks();
    }

    void export_dialog::update(editor_context &context) {
        if (!is_open() && !mRunning && !mUnseen) {
            mRefreshTargets = true;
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
                fail_step(sentence(mReview->failure->cause));
            }
            if (!is_open()) {
                // Nobody can answer. The steps say why there is no export once the window is open again.
                mReview->keep = false;
                mUnasked = true;
            }
        }
        if (mFollows) {
            const export_status *own = own_status(context);
            // The next export may run already.
            if (context.export_cancel_flag() == nullptr || own != &context.last_export_status()) {
                // Its answer went to whoever started it; the steps tell how it ended.
                const bool finished = mState->status.step == DONE_STEP;
                mStopped = !finished && own != nullptr && own->stopped;
                mFailed = !finished && !mStopped;
                if (!finished) {
                    const bool told = mFailed && mStep < mSteps.size() && mSteps[mStep].errors != 0;
                    mStatus = told ? stopped_text(mSteps[mStep].errors, mSteps[mStep].warnings)
                                   : std::string(UNFINISHED_TEXT);
                    fail_step(mStatus);
                } else {
                    mStatus = "The export is finished.";
                    finish_steps(context);
                }
                end_export();
            }
            return;
        }
        if (!mState->response.has_value()) {
            return;
        }
        const protocol_response &response = *mState->response;
        if (response.ok) {
            // A no-player export can succeed as a command without producing a runnable game.
            const auto result = response.result.root();
            if (mSubmittedBackend && (!result.contains("runtimePath") || result["runtimePath"].is_string())) {
                const auto key = target_key(context.user_settings(), mTargetRoot);
                remember_target(context, key, engine::to_string(*mSubmittedBackend));
            }
            // A count as people read it: "1 asset, 64 bytes".
            const u64 assets = response.result.root()["assetCount"].as_u64(0);
            const u64 bytes = response.result.root()["bytes"].as_u64(0);
            const auto amount = bytes < 1024 ? std::format("{} {}", bytes, display::noun_for(bytes, "byte", "bytes"))
                                             : core::str::format_short_bytes(bytes);
            mStatus = std::format("Exported {} {}, {}.", assets, display::noun_for(assets, "asset", "assets"), amount);
            finish_steps(context);
        } else if (const core::json::value held = response.errorDetails.root()["exportedGame"]; held.is_string()) {
            // The command's own words tell an agent which argument to pass; a person gets the question.
            mReplaceFolder = std::string(held.as_string());
            mStatus.clear();
            mShowsSteps = false;
        } else if (response.errorCode == protocol_error_code::CANCELLED) {
            // Nobody could be asked whether to keep it, which is a failure. Else somebody wanted it to end.
            mFailed = mUnasked;
            mStopped = !mUnasked;
            mStatus = mUnasked ? sentence(mReview->failure->cause)
                               : std::string("Export cancelled. The folder is as it was before.");
            if (mStep < mSteps.size() && mSteps[mStep].state == step_state::FAILED) {
                // The check of the game has said why.
                open_output(&mSteps[mStep]);
            } else {
                fail_step(mStatus);
            }
        } else if (response.errorCode == protocol_error_code::BUSY) {
            // The command's own words name a command.
            mStatus = OTHER_EXPORT_TEXT;
            mFailed = true;
            mRefused = true;
            mShowsSteps = false;
        } else {
            const auto [failedStep, cause] = read_failure(response.errorMessage);
            const auto named = std::ranges::find(mSteps, export_step_title(failedStep), &step_row::title);
            mFailed = true;
            if (mStep < mSteps.size()) {
                if (named != mSteps.end()) {
                    // The step the error names, which need not be the last one that was told.
                    begin_step(failedStep);
                }
                mStatus = failure_text(cause, mSteps[mStep].errors, mSteps[mStep].warnings);
            } else {
                // Refused: no step ran, so the rows above the one that fails get no check.
                mStep = static_cast<usize>(named - mSteps.begin());
                mStatus = sentence(cause);
            }
            fail_step(mStatus);
        }
        end_export();
    }

    const export_status *export_dialog::own_status(const editor_context &context) const {
        return mState && mState->number ? context.export_status_of(*mState->number) : nullptr;
    }

    void export_dialog::finish_steps(editor_context &context) {
        // Without a player in the export there was nothing to check.
        std::erase_if(mSteps, [](const step_row &step) { return step.state == step_state::WAITING; });
        for (auto &step : mSteps) {
            if (step.state == step_state::RUNNING) {
                end_step(step, step_state::DONE);
            }
        }
        mStep = mSteps.size();
        if (const auto *own = own_status(context); own != nullptr) {
            show_warnings(own->warnings);
        }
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
            mRefreshTargets = true;
            mSteps.clear();
            mStatus.clear();
            mFailed = false;
            mStopped = false;
        }
    }

    bool export_dialog::asks_to_keep() const noexcept {
        return !mFollows && mRunning && mReview && mReview->failure && !mReview->keep.has_value();
    }

    void export_dialog::take_progress(editor_context &context) {
        for (const auto &told : std::exchange(mState->told, {})) {
            take_log(context, told.logged);
            if (told.level) {
                take_line(context, *told.level, told.text, true);
            } else {
                begin_step(told.text);
            }
        }
        take_log(context, context.console().last_seq());
        mWaiting = !mState->status.waitingFor.empty();
        mStatus = mState->status.waitingFor;
        if (const auto *own = own_status(context); own != nullptr) {
            // Kept, as the context only knows the latest exports, and this one's outcome may show for long.
            mLogFile = own->logFile;
            mLogProblem = own->logProblem;
        }
    }

    void export_dialog::take_log(editor_context &context, u64 last) {
        if (last <= mLogged) {
            return;
        }
        const auto count = static_cast<usize>(last - mLogged);
        for (const auto &record : context.console().read({.sinceSeq = mLogged, .limit = count})) {
            if (record.seq > last) {
                break;
            }
            constexpr std::string_view PREFIX = "export: ";
            std::string_view text = record.text;
            const bool own = text.starts_with(PREFIX);
            text.remove_prefix(own ? PREFIX.size() : 0);
            take_line(context, record.level, text, own);
        }
        mLogged = last;
    }

    void export_dialog::take_line(editor_context &context, core::log_level level, std::string_view text, bool own) {
        // The output of a failed step ends with why it failed.
        if (mStep >= mSteps.size() || mSteps[mStep].state == step_state::FAILED) {
            return;
        }
        auto &step = mSteps[mStep];
        const auto root = context.has_project() ? context.project()->root_directory() : std::filesystem::path();
        auto line = read_output(level, text, own, root);
        if (line.text.empty()) {
            return;
        }
        // A build repeats its errors and warnings at the end.
        const bool problem = line.level >= core::log_level::WARN;
        if (problem && !step.problems.emplace(core::str::trim(line.text.text())).second) {
            return;
        }
        if (line.compiler) {
            ++(line.level >= core::log_level::ERR ? step.errors : step.warnings);
        }
        step.say(std::move(line.text));
        if (step.log.size() > MAX_LOG_LINES) {
            // The errors stay as long as there is anything else.
            const auto oldest = std::ranges::find_if(step.log, [](const string_builder &entry) {
                return entry.pieces().front().colour != kit::colour_token::ERR;
            });
            step.forget(oldest == step.log.end() ? 0 : static_cast<usize>(oldest - step.log.begin()));
        }
    }

    void export_dialog::begin_step(std::string_view name) {
        const auto running = [this] { return std::ranges::find(mSteps, step_state::RUNNING, &step_row::state); };
        const auto title = export_step_title(name);
        if (title.empty()) {
            // The export is done.
            if (const auto row = running(); row != mSteps.end()) {
                end_step(*row, step_state::DONE);
            }
            return;
        }
        if (mStep < mSteps.size() && mSteps[mStep].title == title) {
            return;
        }
        auto row = std::ranges::find(mSteps, title, &step_row::title);
        const bool listed = row != mSteps.end();
        for (auto &step : mSteps) {
            const bool passed = ends_before(step.title, name);
            // The files are written on after the check of the game, whose row stands last. It ends then as well.
            const bool ends = step.state == step_state::RUNNING ? passed || listed
                                                                : step.state == step_state::WAITING && passed;
            if (ends) {
                end_step(step, step_state::DONE);
            }
        }
        if (!listed) {
            // The pipeline names every step, also one without work for this project. Those have no row, and what they
            // log goes to the one that runs, or to the next.
            if (running() != mSteps.end()) {
                return;
            }
            row = std::ranges::find(mSteps, step_state::WAITING, &step_row::state);
            if (row == mSteps.end()) {
                return;
            }
        }
        row->state = step_state::RUNNING;
        mStep = static_cast<usize>(row - mSteps.begin());
        mStepWatch.start();
    }

    void export_dialog::end_step(step_row &row, step_state state) {
        if (row.state == step_state::RUNNING) {
            row.seconds += mStepWatch.elapsed_seconds();
        }
        row.state = state;
        row.open = false;
    }

    void export_dialog::fail_step(std::string_view cause) {
        if (mSteps.empty()) {
            return;
        }
        // An export that ended before it began has not got past its first step.
        mStep = mStep < mSteps.size() ? mStep : 0;
        auto &step = mSteps[mStep];
        const bool ran = step.state != step_state::WAITING;
        end_step(step, step_state::FAILED);
        const auto time = ran ? std::format(" after {:.1f} s", step.seconds) : std::string();
        string_builder end = {};
        end.append_problem(std::format("{} {}{}\n{}", step.title, mStopped ? "stopped" : "failed", time, cause));
        step.say(std::move(end));
        open_output(&step);
    }

    void export_dialog::open_output(step_row *row) {
        for (auto &step : mSteps) {
            step.open = &step == row;
        }
    }

    void export_dialog::show_warnings(const std::vector<export_warning> &warnings) {
        const auto failed = std::ranges::find(mSteps, step_state::FAILED, &step_row::state);
        auto shows = mSteps.end();
        for (const auto &warning : warnings) {
            const auto &step = warning.step;
            const auto &text = warning.text;
            auto found = std::ranges::find(mSteps, export_step_title(step), &step_row::title);
            if (found == mSteps.end()) {
                const auto last = std::find_if(mSteps.rbegin(), mSteps.rend(), [](const step_row &row) {
                    return row.state != step_state::FAILED;
                });
                found = last == mSteps.rend() ? mSteps.end() : std::prev(last.base());
            }
            if (found == mSteps.end() || found == failed) {
                // The check of the game that a person kept has said so itself.
                continue;
            }
            shows = shows == mSteps.end() ? found : std::max(shows, found);
            // One that was logged as it came up moves to the end, where it is seen.
            const auto shown = sentence(text);
            for (auto &row : mSteps) {
                for (usize i = row.log.size(); i-- > 0;) {
                    if (sentence(row.log[i].text()) == shown) {
                        row.forget(i);
                    }
                }
            }
            if (warning.files) {
                const auto &files = *warning.files;
                found->files.emplace(found->said, files);
                if (!files.script.empty()) {
                    const auto leaf = files.script.substr(files.script.rfind('/') + 1);
                    const auto kind = files.type == "conjure.scene.scene" ? "a scene" :
                      files.type == "conjure.scene.prefab" ? "a prefab" : "an asset";
                    const auto from = files.prefix.empty() ? std::string() : std::format(" from '{}'", files.prefix);
                    found->say(own_warning(std::format(
                      "{}, line {}, builds {} path{}. Choose the files it can load.", leaf, files.line, kind, from
                    )));
                    continue;
                }
            }
            found->say(own_warning(text));
        }
        if (shows == mSteps.end() && !warnings.empty()) {
            shows = failed;
        }
        if (shows != mSteps.end()) {
            open_output(&*shows);
        }
    }

    void export_dialog::decorate(editor_context &context, kit::panel_shell &shell) {
        if (kit::current() == nullptr || context.project() == nullptr || !mShowsSteps) {
            shell.set_prompt("form");
            return;
        }
        // What draw_contents() is about to draw.
        const auto &tokens = kit::require_kit().tokens();
        shell.set_prompt("steps", height_around_steps(tokens) + lay_out_steps(mMostSteps, tokens).height);
    }

    void export_dialog::refresh_targets(editor_context &context) {
        const auto &root = context.project()->root_directory();
        const bool first = mTargetRoot != root;
        if (first) {
            mTargetRoot = root;
            mBackend.reset();
            mPlayerChanged = false;
        }
        const auto offered = mPlayerBackends ? mPlayerBackends(context) : std::vector<backend>{};
        mTargets.clear();
        for (const auto choice : {backend::D3D12, backend::VULKAN}) {
            if (std::ranges::find(offered, choice) != offered.end()) {
                mTargets.push_back(choice);
            }
        }
        const auto &targets = context.user_settings().exportTargets;
        const auto key = target_key(context.user_settings(), root);
        if (const auto saved = targets.find(key); saved != targets.end()) {
            const auto found = std::ranges::find_if(mTargets, [&saved](backend choice) {
                return engine::to_string(choice) == saved->second;
            });
            if (found == mTargets.end()) {
                remember_target(context, key, {});
                mPlayerChanged = !mBackend;
            } else if (first) {
                mBackend = *found;
            }
        }
        if (mBackend && std::ranges::find(mTargets, *mBackend) == mTargets.end()) {
            mBackend.reset();
            mPlayerChanged = true;
        }
        mRefreshTargets = false;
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
        // Check the package on entry, not every frame. The selection follows the API, never its row number.
        if (mRefreshTargets || mTargetRoot != project.root_directory()) {
            refresh_targets(context);
        }
        kit::prompt_form_row("Platform Target", false);
        {
            const kit::disabled_scope unavailable(mTargets.empty());
            std::array<std::string_view, 2> names = {};
            const usize count = mTargets.size();
            usize selected = count;
            for (usize i = 0; i < count; ++i) {
                names[i] = target_label(mTargets[i]);
                if (mBackend == mTargets[i]) {
                    selected = i;
                }
            }
            const kit::enum_field_props targets = {
                .names = {names.data(), count},
                .placeholder = "Choose...",
                .height = kit::field_height::REGULAR
            };
            if (kit::enum_field(BACKEND_KEY, selected, targets).committed) {
                mBackend = mTargets[selected];
                mPlayerChanged = false;
            }
        }
        if (mTargets.empty()) {
            support::problem_line(NO_PLAYER_TEXT);
        } else if (mPlayerChanged) {
            support::hint_line(CHANGED_PLAYER_TEXT);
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
                      LOG_EDITOR, "{}",
                      support::failure_text(
                        "Couldn't save Check Game Startup.",
                        saved.get_error().message(),
                        support::SESSION_CHOICE
                      )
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
            mLeaving = kit::prompt_heading("export_heading", "Export Your Game", true);
            draw_form(context);
            if (mFailed) {
                support::problem_line(mStatus);
            }
        }
        draw_buttons(context);
        draw_replace_question(context);
        draw_stop_question(context);
        if (mShowsSteps) {
            (void) mFiles->draw(context);
        }
    }

    void export_dialog::draw_steps(editor_context &context) {
        const auto &tokens = kit::require_kit().tokens();
        // Whether to keep a game that didn't start is a decision, so there is no way around it.
        mLeaving = kit::prompt_heading(
          "export_heading",
          mRunning ? "Exporting..." : mStopped ? "Export Stopped" : mFailed ? "Export Failed" : "Export Finished",
          !asks_to_keep()
        );
        kit::detail::set_line_gap(kit::popup_px(TITLE_GAP, tokens));
        const auto start = kit::save_layout_state();
        const f32 note = kit::popup_px(STEP_NOTE_LINE, tokens) * static_cast<f32>(STEP_NOTE_LINES);
        const auto layout = lay_out_steps(mMostSteps, tokens);
        const math::vec2 size(std::max(1.0f, kit::available_width()), layout.height);
        const auto room = kit::rect::at(kit::layout_cursor(), size);
        {
            const kit::widget_scope place("steps", room, kit::detail::frame_options(kit::widget_kind::CONTAINER));
        }
        kit::detail::set_line_gap(0.0f);
        const kit::layout_guard below;
        kit::restore_layout_state(start);

        prompt lines = {};
        const bool locked = mFailed || mStopped || asks_to_keep();
        for (auto &step : mSteps) {
            prompt_step shown = {
              .name = std::string(step.title),
              .state = step.state,
              .log = step.log,
              .numbers = step.numbers,
              .logHeight = layout.output,
              .open = step.open
            };
            if (step.state == step_state::RUNNING && mState != nullptr && mState->status.step == IMPORT_EXPORT_STEP) {
                const auto imports = context.imports().progress();
                shown.total = imports.total;
                shown.done = imports.total - std::min(imports.remaining, imports.total);
            } else if (step.state == step_state::RUNNING && mRunning) {
                if (const auto *own = own_status(context)) {
                    shown.total = static_cast<usize>(own->piece.total);
                    shown.done = static_cast<usize>(own->piece.done);
                }
            }
            if (!locked && step.open && !step.files.empty()) {
                shown.actions.resize(step.log.size());
                for (usize i = 0; i < step.numbers.size(); ++i) {
                    const auto found = step.files.find(step.numbers[i]);
                    if (found != step.files.end()) {
                        shown.actions[i] = {"Include Files...", [this, &context, hint = &found->second] {
                            mFiles->request(context, hint->type, hint->prefix);
                        }};
                    }
                }
            }
            std::function<void(bool)> toggled = {};
            if (!locked) {
                toggled = [this, &step](bool open) { open_output(open ? &step : nullptr); };
            }
            lines.add_step(std::move(shown), std::move(toggled));
        }
        lines.draw_lines();
        draw_step_note(context, {{room.min.x, room.max.y - note}, room.max});
    }

    void export_dialog::draw_step_note(editor_context &context, const kit::rect &area) {
        if (mFailed || mStopped) {
            // The output of the step it ended in says why.
            return;
        }
        if (const auto feedback = mFiles->feedback(context); !feedback.empty() && !mRunning && !asks_to_keep()) {
            const auto &tokens = kit::require_kit().tokens();
            const f32 side = tokens.px(kit::metric::ICON);
            const f32 left = area.min.x + side + tokens.px(kit::metric::GAP_ROW);
            const f32 mid = area.centre().y;
            const auto green = kit::colour_token::ONLINE;
            const kit::rect first = {{left, area.min.y}, {area.max.x, mid}};
            const kit::rect second = {{left, mid}, area.max};
            kit::widget_scope tick("added", first, kit::detail::frame_options(kit::widget_kind::LABEL));
            tick.paint().icon("check.tick", {area.min.x, first.centre().y - side * 0.5f}, side, green);
            tick.paint().text_in(kit::type_role::BODY, first, green, feedback);
            const auto next = feedback.starts_with("1 ") ? "Export again to include it in your game." :
              "Export again to include them in your game.";
            kit::label({.text = next, .colour = kit::colour_token::MUTED}, second);
            return;
        }
        std::string text = mStatus;
        auto colour = kit::colour_token::MUTED;
        if (asks_to_keep()) {
            text = std::format(
              "{} Keep this export?{}",
              mReview->failure->status == "timedOut" ? "The game didn't start in time."
                                                     : "The game stopped with an error when it started.",
              context.replacing_export() ? " It replaces the earlier one." : ""
            );
            colour = kit::colour_token::BODY_TEXT;
        } else if (mWaiting) {
            // What a person has to do before the export goes on.
            colour = kit::colour_token::WARNING;
        } else if (mRefused && mRunning) {
            text = OTHER_EXPORT_TEXT;
            colour = kit::colour_token::ERR;
        } else if (const auto *own = own_status(context); mRunning && own && !own->piece.action.empty()) {
            const auto &piece = own->piece;
            text = piece.action;
            if (piece.total != 0) {
                const auto amount = [&](u64 count) {
                    return piece.bytes ? core::str::format_short_bytes(count) : std::to_string(count);
                };
                text += std::format(" ({} of {})", amount(piece.done), amount(piece.total));
            }
        }
        if (!text.empty()) {
            support::cut_paragraph("note", text, area, STEP_NOTE_LINES, colour);
        }
    }

    void export_dialog::draw_log_file_button(editor_context &context) {
        std::string problem = {};
        if (!mLogProblem.empty()) {
            problem = std::format("The log file could not be written: {}", mLogProblem);
        } else if (mLogFile.empty()) {
            problem = "The export did not start, so it has no log file.";
        }
        const kit::button_props props = {.label = "Go to Log File"};
        const auto &kit = kit::require_kit();
        const auto place = kit::rect::at(kit::layout_cursor(), kit::measure(props, kit.metrics(), kit.tokens()));
        // The other buttons stand on the same line.
        const kit::layout_guard guard;
        bool pressed = false;
        {
            const kit::disabled_scope disabled(!problem.empty());
            pressed = kit::button(LOG_FILE_KEY, props, place);
        }
        (void) kit::tooltip(problem);
        if (!pressed || !context.file_opener()) {
            return;
        }
        const core::result<void> shown = context.file_opener()(mLogFile, true);
        if (!shown.has_value()) {
            CONJURE_LOG_WARN(
              LOG_EDITOR, "Could not show the export's log file: {}", shown.get_error().message()
            );
        }
    }

    void export_dialog::draw_buttons(editor_context &context) {
        struct choice {
            std::string_view key = {};
            kit::button_props props = {};
            // Why the button is disabled, for its tooltip. Empty while it can be pressed.
            std::string_view off = {};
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
            // An export builds the project's C++ add-ons and its scripts, so there is none in Safe Mode.
            choices.push_back({
              EXPORT_KEY,
              {.label = "Export", .look = MAIN},
              export_requirement(
                context.safe_mode(),
                !support::trim_path_text(mDirectory).empty(),
                !mTargets.empty(),
                mBackend.has_value()
              )
            });
        } else if (!mRunning && (mFailed || mStopped)) {
            choices.push_back({BACK_KEY, {.label = "Back"}});
        }
        choices.push_back(
          keeps ? choice{DISCARD_KEY, {.label = "Discard"}} :
          mRunning || !mShowsSteps ? choice{CANCEL_KEY, {.label = "Cancel"}} : choice{CLOSE_KEY, {.label = "Close"}}
        );
        const kit::kit_context &kit = kit::require_kit();
        const math::vec2 cursor = kit::layout_cursor();
        if (mShowsSteps) {
            draw_log_file_button(context);
        }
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
            {
                const kit::disabled_scope off(!item.off.empty());
                if (kit::button(item.key, item.props, place)) {
                    pressed = item.key;
                }
            }
            (void) kit::tooltip(item.off);
        }
        const bool escape = kit::window_focused() && !kit::text_input_active() && !kit::any_popup_open() &&
          kit::key_pressed(platform::key::ESCAPE);
        if (pressed.empty() && (escape || mLeaving)) {
            pressed = choices.back().key;
        }
        if (pressed == EXPORT_KEY) {
            start_export(context);
        } else if (pressed == KEEP_KEY || pressed == DISCARD_KEY) {
            mReview->keep = pressed == KEEP_KEY;
            open_output(nullptr);
        } else if (pressed == BACK_KEY) {
            leave_steps();
        } else if (!pressed.empty() && mRunning) {
            mStopping = context.export_cancel_flag();
        } else if (!pressed.empty()) {
            leave_steps();
            mRefreshTargets = true;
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
        const std::string folder = support::native_path_text(support::path_from_utf8(mReplaceFolder));
        question.add_text_line(std::move(line.append_strong(folder).append(".")));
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
        if (mRunning || asks_to_replace() || project == nullptr || context.safe_mode() || directory.empty()) {
            return;
        }
        // The command also has callers without a form. Keep its project default, including Auto, for them.
        mSubmittedBackend = mBackend;
        const auto choice = mSubmittedBackend.value_or(project->description().rendering.backend);
        // Freeze all choices across the Replace question. Editing the form cannot redirect that answer.
        mSubmitted = core::json::object({
          {"directory", directory},
          {"name", mName},
          {"appendTimecode", mAppendTimecode},
          {"graphicsBackend", engine::to_string(choice)},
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
        if (mSubmittedBackend) {
            // Installation can change while the form or the Replace question is open. Never fall through to
            // the command's no-player export or silently substitute another API.
            const bool sameProject = mTargetRoot == context.project()->root_directory();
            refresh_targets(context);
            if (!sameProject || std::ranges::find(mTargets, *mSubmittedBackend) == mTargets.end()) {
                mPlayerChanged = true;
                mReview.reset();
                return;
            }
        }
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
        mState->number = mState->status.number;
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
                const u64 number = context.last_export_status().number;
                if (state->response || state->number.value_or(number) != number) {
                    // The next export, before the window has seen how this one ended.
                    return;
                }
                state->number = number;
                state->status.step = std::string(event.data.root()["message"].as_string(""));
                state->told.push_back({.text = state->status.step, .logged = context.console().last_seq()});
                state->status.waitingFor = std::string(event.data.root()["waitingFor"].as_string(""));
                state->status.fraction = event.data.root()["fraction"].as_f32(0.0f);
            }
        });
        context.events().set_subscriptions(state->clientId, event_bit(editor_event::PROGRESS));
        context.set_export_line_sink([state, &context](u64 number, core::log_level level, std::string_view line) {
            if (state->number == number) {
                state->told.push_back({std::string(line), level, context.console().last_seq()});
            }
        });
        state->registered = true;
        mRunning = true;
        mFollows = follows;
        mUnasked = false;
        mFailed = false;
        mStopped = false;
        mWaiting = false;
        mStatus.clear();
        mLogFile.clear();
        mLogProblem.clear();
        mShowsSteps = true;
        *mFiles = {};
        mSteps.clear();
        const auto add_row = [this](std::string_view step) {
            const auto title = export_step_title(step);
            if (std::ranges::find(mSteps, title, &step_row::title) == mSteps.end()) {
                mSteps.push_back({.title = title});
            }
        };
        // A client may export with the last build of the C++ add-ons, or without the check of the game.
        const export_status &last = context.last_export_status();
        if (context.has_project()) {
            const auto project = editor::support::with_extensions_on_disk(*context.project());
            const bool builds = !follows || last.buildsModule;
            for (const auto name : engine::export_pipeline::steps_with_work(project, context.modules(), builds)) {
                add_row(name);
            }
        }
        if (follows ? last.checksStartup : mSubmitted.root()["checkStartup"].as_bool(false)) {
            add_row(CHECK_STEP);
        }
        mStep = mSteps.size();
        mMostSteps = mSteps.size();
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
        mContext->set_export_line_sink({});
        mState->registered = false;
    }
}
