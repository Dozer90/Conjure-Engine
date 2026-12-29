#include "editor_platform.h"

#include "conjure/editor/editor_application.h"
#include "conjure/editor/editor_options.h"
#include "conjure/editor/headless_runner.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/project_trust.h"
#include "conjure/editor/ui/editor_layer.h"

#include "conjure/core/error.h"
#include "conjure/core/log.h"
#include "conjure/core/result.h"
#include "conjure/engine/application_desc.h"
#include "conjure/engine/engine_error.h"
#include "conjure/engine/exit_code.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <iostream>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// conjure_editor (docs/design/04_editor.md 3.1, 3.11, 8): parses the editor command line, builds an
// editor_application and runs it. Exit codes:
//
//   0  ok
//   1  a command of --exec failed, or --export failed
//   2  engine or project startup failure: project.json missing or invalid (its own settings included), a project
//      nobody answered for where no window can ask (PROJECT_NOT_TRUSTED: --trust-project, or project.trust
//      beforehand), a device or subsystem that did not start, an explicit --ai-port that is busy in headless
//      mode; also a frame failure. A windowed editor (not --headless, --exec or --export) whose --project cannot
//      be opened does not exit: it starts on the start screen, which says why
//      (editor_application::falls_back_to_start_screen)
//   3  bad arguments: a bad editor flag, an option neither the editor nor the engine knows, a bad engine flag
//      value or one that makes the merged configuration invalid, an unreadable --exec file
//   4  the graphics device was lost: in a window, or headless with --offscreen --software-adapter (a real device)
//      while serving the AI protocol. --exec and --export do not return it: they exit with what their requests
//      reported
//
// The arguments are read as UTF-8 (editor_platform.h; on Windows the manifest makes UTF-8 the process code page),
// so a project path outside the legacy code page opens. Whenever standard output carries protocol lines
// (--ai-stdio, --exec without --out, --export) every log message goes to standard error instead. With --ai-stdio
// the reader thread may still block in getline on the terminal when the session ends, so the process leaves
// through std::quick_exit after an orderly shutdown instead of waiting for it.
//
// Project trust (04_editor.md D27): this is the one place that names the per-user trust store. Without
// --trust-store the answers are remembered in default_trust_store_file(); when the system names no such folder a
// WARN says that answers hold for the session only.
//
// On Windows the file is compiled twice (04_editor.md D29): into conjure_editor, a GUI program, and into its console
// twin conjure_editor_cli. CMake names the executable in CONJURE_EDITOR_PROGRAM_NAME, so the twin's messages, its
// help hint and the usage line of its --help name the twin: the GUI editor prints nothing to a terminal that starts
// it. A GUI editor started from a shortcut has no standard streams, so a start that fails before the window opens is
// also shown in an error box, and --help in an information box, as the runtime does (editor_platform.h).

#ifndef CONJURE_EDITOR_PROGRAM_NAME
    #define CONJURE_EDITOR_PROGRAM_NAME "conjure_editor"
#endif

namespace {
    using namespace conjure;

    constexpr int EXIT_STARTUP_FAILURE = editor::EXIT_STARTUP_FAILURE;  // 04_editor.md 3.11
    constexpr int EXIT_BAD_ARGUMENTS = static_cast<int>(engine::exit_code::BAD_ARGUMENTS);
    constexpr std::string_view PROGRAM_NAME = CONJURE_EDITOR_PROGRAM_NAME;

    /// <summary>
    /// The editor's options text with its usage line naming this executable, so a usage line copied into a script
    /// on Windows names the console twin, which a shell waits for (04_editor.md D29).
    /// </summary>
    std::string help_text() {
        std::string text = editor::editor_options_help();
        constexpr std::string_view USAGE_PROGRAM = "conjure_editor ";
        if (text.starts_with(USAGE_PROGRAM)) {
            text.replace(0, USAGE_PROGRAM.size() - 1, PROGRAM_NAME);
        }
        return text;
    }

    /// <summary>
    /// Shows 'message', which has just gone to standard error, in an error box when nothing reads standard error:
    /// the Windows GUI editor started from a shortcut (04_editor.md D29) must not end a failed start without a word.
    /// </summary>
    void show_failure_without_standard_error(std::string_view message) {
        if (!editor_app::has_standard_error()) {
            editor_app::show_error_dialog(PROGRAM_NAME, message);
        }
    }

    /// <summary>
    /// Replaces the console sink, which writes every message below WARN to standard output, with one that writes
    /// every message to standard error, uncoloured. For the lifetime of the process: standard output belongs to
    /// the protocol. Standard error is unbuffered and fprintf locks the stream per call, so concurrent writers
    /// are safe.
    /// </summary>
    void route_log_to_standard_error() {
        core::log::set_console_enabled(false);
        core::log::add_sink(std::make_shared<core::callback_log_sink>([](const core::log_message &message) {
            const std::string line = core::format_log_line(message);
            std::fprintf(stderr, "%s\n", line.c_str());
        }));
    }

    /// <summary>
    /// The exit code of a failed initialise(): 3 when the arguments are at fault (an unknown option, a bad flag
    /// value, or a flag that makes the merged configuration invalid), 2 for everything else. An invalid merge is
    /// the project's fault when the merge without any engine flag fails the same way (as conjure_runtime decides).
    /// </summary>
    [[nodiscard]] int startup_exit_code(const editor::editor_options &options, const core::error &error) {
        if (error.is(engine::engine_error::BAD_ARGUMENTS)) {
            return EXIT_BAD_ARGUMENTS;
        }
        if (!error.is(engine::engine_error::INVALID_CONFIG)) {
            return EXIT_STARTUP_FAILURE;
        }
        // --no-scripting stays in effect through options.noScripting, which make_engine_desc applies itself.
        editor::editor_options bare = options;
        bare.engineArguments.clear();
        const core::result<engine::application_desc> merged =
          editor::editor_application::make_engine_desc(bare, options.projectPath);
        if (!merged.has_value() && merged.get_error().is(engine::engine_error::INVALID_CONFIG)) {
            return EXIT_STARTUP_FAILURE;
        }
        return EXIT_BAD_ARGUMENTS;
    }

    int run_editor(std::span<const std::string_view> arguments) {
        const core::result<editor::editor_options> parsed = editor::parse_editor_options(arguments);
        if (!parsed.has_value()) {
            const std::string message = parsed.get_error().message();
            std::cerr << PROGRAM_NAME << ": " << message << "\n\n" << help_text();
            show_failure_without_standard_error(
              std::format("{}\n\nRun '{} --help' for the options.", message, PROGRAM_NAME)
            );
            return EXIT_BAD_ARGUMENTS;
        }
        editor::editor_options options = parsed.value();
        if (options.showHelp) {
            const std::string help = help_text();
            std::cout << help;
            if (!editor_app::has_standard_output()) {
                editor_app::show_info_dialog(PROGRAM_NAME, help);
            }
            return static_cast<int>(engine::exit_code::OK);
        }
        if (options.stdout_carries_protocol()) {
            route_log_to_standard_error();
        }
        editor::editor_application application = {};
        application.show_startup(options, editor::ui::create_startup_window());
        if (options.trustStoreFile.empty()) {
            core::result<std::filesystem::path> store = editor::default_trust_store_file();
            if (store.has_value()) {
                options.trustStoreFile = std::move(store).value();
            } else {
                CONJURE_LOG_WARN(
                  editor::LOG_EDITOR,
                  "project trust: answers are not remembered beyond this run ({}); --trust-store <file> names a "
                  "store",
                  store.get_error().message()
                );
            }
        }
        const core::result<void> initialised = application.initialise(options, [](editor::editor_context &context) {
            return editor::ui::create_editor_layer(context);
        });
        if (!initialised.has_value()) {
            const std::string message = initialised.get_error().to_string();
            std::cerr << PROGRAM_NAME << ": " << message << '\n';
            application.shutdown();
            const int exitCode = startup_exit_code(options, initialised.get_error());
            if (exitCode == EXIT_BAD_ARGUMENTS) {
                std::cerr << PROGRAM_NAME << ": run '" << PROGRAM_NAME << " --help' for the options\n";
            }
            show_failure_without_standard_error(message);
            return exitCode;
        }
        const int exitCode = application.run();
        application.shutdown();
        if (options.aiStdio) {
            std::cout.flush();
            std::cerr.flush();
            std::quick_exit(exitCode);
        }
        return exitCode;
    }
}

int main(int argc, char **argv) {
    const std::vector<std::string> storage = conjure::editor_app::utf8_arguments(argc, argv);
    const std::vector<std::string_view> arguments(storage.begin(), storage.end());
    return run_editor(arguments);
}
