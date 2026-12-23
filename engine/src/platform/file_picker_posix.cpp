#include "conjure/platform/file_picker.h"
#include "platform/file_picker_internal.h"

#include "conjure/platform/log_category.h"
#include "conjure/platform/native_handle.h"
#include "conjure/platform/window.h"

#include "conjure/core/jobs/dedicated_thread.h"
#include "conjure/core/log.h"
#include "conjure/core/process.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>

// POSIX backend of file_picker.h: on Linux the desktop's own picker program, zenity or else kdialog, run through
// core::process with an argument list, never a shell, on a short-lived thread, and read from its output. Until that
// thread is done (the program ended and every process that inherited its output closed it) the window's events are
// processed (the desktop would call a window that stops answering frozen) and the input among them dropped. A program
// that ran and failed is logged with its first line of standard error. macOS has no backend yet: like a Linux desktop
// with neither program, it has no picker.

using namespace conjure;
using namespace conjure::platform;

namespace {

    /// <summary>
    /// True when a folder of PATH holds an executable 'name'. Empty entries (the working folder) are not searched.
    /// </summary>
    [[nodiscard]] bool on_path(std::string_view name) {
        const char *variable = std::getenv("PATH");
        std::string_view folders = variable != nullptr ? std::string_view(variable) : std::string_view();
        while (!folders.empty()) {
            const usize colon = std::min(folders.find(':'), folders.size());
            const std::string folder(folders.substr(0, colon));
            folders.remove_prefix(std::min(colon + 1, folders.size()));
            if (!folder.empty() && ::access((folder + "/" + std::string(name)).c_str(), X_OK) == 0) {
                return true;
            }
        }
        return false;
    }

    /// <summary>
    /// Runs the picker program to its end on a thread of its own, the window answering the desktop through 'waiting'
    /// until the run is done, its output drained included; nullopt (logged) if it could not be run. One wait spans
    /// every run of a pick, so a rerun still keeps only the newest pointer move.
    /// </summary>
    [[nodiscard]] std::optional<core::process_result> run_picker_program(
      detail::picking_wait &waiting,
      core::process_desc desc
    ) {
        // stderr is captured so the toolkit's warnings stay out of the editor's console; read when the program fails.
        desc.captureStderr = true;
        std::optional<core::result<core::process_result>> ended = std::nullopt;
        std::atomic<bool> done = false;
        core::jobs::dedicated_thread runner("file picker", [&](std::stop_token) {
            ended.emplace(core::process::run(desc));
            done.store(true, std::memory_order_release);
        });
        while (!done.load(std::memory_order_acquire)) {
            waiting.wait(detail::PICKER_WAIT_SECONDS);
        }
        runner.join();
        // The thread sets 'ended' before 'done', so it holds the run's outcome here.
        core::result<core::process_result> &outcome = *ended;
        if (!outcome.has_value()) {
            const std::string reason = outcome.get_error().to_string();
            CONJURE_LOG_WARN(LOG_PLATFORM, "file picker: {} could not be run: {}", desc.executable, reason);
            return std::nullopt;
        }
        return std::move(outcome).value();
    }
}

std::string detail::find_system_picker(const native_window_handle &owner, std::string &program) {
    if (owner.kind == native_handle_kind::COCOA) {
        return "This system has no file picker yet: type the path.";
    }
    for (const std::string_view name : {std::string_view("zenity"), std::string_view("kdialog")}) {
        if (on_path(name)) {
            program = std::string(name);
            return {};
        }
    }
    return "No file picker found (zenity or kdialog): type the path, or install one.";
}

std::optional<std::string> detail::show_system_picker(
  window &owner,
  std::string_view program,
  const file_picker_request &request
) {
    // On X11 the dialog is tied to the window, so it opens in front of it. Wayland has no way to say so: there the
    // desktop places it, maybe behind a full-screen editor.
    const native_window_handle handle = owner.native_handle();
    const u64 parent = handle.kind == native_handle_kind::X11 ? handle.x11Window : 0;
    core::process_desc desc = {.executable = std::string(program)};
    desc.arguments = picker_arguments(program, request, parent);
    detail::picking_wait waiting(owner);
    std::optional<core::process_result> ended = run_picker_program(waiting, desc);
    // 0 is a pick, 1 a cancel; a zenity that rejects --attach (a GTK 4 build may) exits 255 at once: rerun without it.
    if (program == "zenity" && parent != 0 && ended.has_value() && ended->exitCode == 255) {
        desc.arguments = picker_arguments(program, request);
        ended = run_picker_program(waiting, desc);
    }
    if (!ended.has_value()) {
        return std::nullopt;
    }
    // Any code but a pick or a cancel is a program that failed (a crash, a missing library): said, never silent.
    if (const std::string problem = picker_exit_problem(program, ended->exitCode, ended->standardError);
        !problem.empty()) {
        CONJURE_LOG_WARN(LOG_PLATFORM, "file picker: {}", problem);
        return std::nullopt;
    }
    if (ended->exitCode != 0) {
        return std::nullopt;
    }
    return picker_output_path(ended->standardOutput);
}
