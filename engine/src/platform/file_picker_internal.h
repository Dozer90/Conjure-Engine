#pragma once

// The parts of file_picker.h below the class: the backend's two halves (file_picker_windows.cpp,
// file_picker_posix.cpp) and the plain functions the tests check on every host (zenity's and kdialog's arguments and
// output). Private to engine/src/platform.

#include "conjure/platform/event.h"
#include "conjure/platform/file_picker.h"
#include "conjure/platform/native_handle.h"

#include "conjure/core/types.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace conjure::platform::detail {

    /// <summary>
    /// How long one wait for the window's events lasts while a dialog is up.
    /// </summary>
    inline constexpr f64 PICKER_WAIT_SECONDS = 0.05;

    /// <summary>
    /// The backend's half of the constructor, for a real window: why it has no picker ("" when it has one), and on
    /// Linux the program found ('program').
    /// </summary>
    [[nodiscard]] std::string find_system_picker(const native_window_handle &owner, std::string &program);

    /// <summary>
    /// The backend's half of pick(): shows the dialog and waits for it.
    /// </summary>
    [[nodiscard]] std::optional<std::string> show_system_picker(
      window &owner,
      std::string_view program,
      const file_picker_request &request
    );

    /// <summary>
    /// The waits of one dialog: each processes the window's events outside pump_events(), so the desktop sees it
    /// answer while the dialog is up, and filters what they recorded since the first (filter_while_picking); the rest
    /// waits for the next pump. Made as the dialog opens, on the main thread.
    /// </summary>
    class picking_wait final {
        private:
            window *mOwner = nullptr;
            usize mFrom = 0;            // the window's pending events before the dialog opened stay as they are

        public:
            explicit picking_wait(window &owner);

        public:
            /// <summary>
            /// Waits up to 'seconds' for the window's events (a window of another backend: sleeps).
            /// </summary>
            void wait(f64 seconds);
    };

    /// <summary>
    /// True for the input a waiting picker drops: a press, a repeat, a typed character, a scroll. A release is kept,
    /// so nothing stays held, and so is every window event (focus, size, close, a drop), a gamepad's and a pointer
    /// move (filter_while_picking keeps the newest).
    /// </summary>
    [[nodiscard]] bool dropped_while_picking(const event &value) noexcept;

    /// <summary>
    /// Filters the events 'pending' recorded from index 'from' on while a dialog was up: the dropped input goes
    /// (dropped_while_picking), and of the pointer moves only the newest stays, so the first click after the dialog
    /// lands where the pointer is. The order of what stays is kept.
    /// </summary>
    void filter_while_picking(std::vector<event> &pending, usize from);

    /// <summary>
    /// The folder a dialog opens in, absolute against the working folder in UTF-8 with '/' ("" stays ""): zenity
    /// ignores a relative one, and the other dialogs would read it each their own way. Kept as it is when the
    /// working folder cannot be read.
    /// </summary>
    [[nodiscard]] std::string absolute_folder(std::string_view folder);

    /// <summary>
    /// 'picked' when it names an existing file or folder (or is nullopt); otherwise a WARN and nullopt, so a path a
    /// picker gave back wrongly is never taken as the person's choice.
    /// </summary>
    [[nodiscard]] std::optional<std::string> checked_pick(std::optional<std::string> picked);

    /// <summary>
    /// A filter's extensions as patterns joined by 'separator': "png jpg" with ' ' gives "*.png *.jpg"; "*" stays.
    /// </summary>
    [[nodiscard]] std::string filter_patterns(std::string_view extensions, char separator);

    /// <summary>
    /// The arguments 'program' ("zenity" or "kdialog") runs with, one per element, never quoted: core::process passes
    /// them as they are, spaces and non-Latin text included. A 'parent' X11 window id (0: none) ties the dialog to it.
    /// </summary>
    [[nodiscard]] std::vector<std::string> picker_arguments(
      std::string_view program,
      const file_picker_request &request,
      u64 parent = 0
    );

    /// <summary>
    /// The path a picker program printed: its output without the final line break ("\n" or "\r\n"), so a name
    /// with a line break in it stays whole; nullopt when nothing is left.
    /// </summary>
    [[nodiscard]] std::optional<std::string> picker_output_path(std::string_view output);

    /// <summary>
    /// Why a picker program that ran gave no answer, for the log: "" for a pick (exit code 0) or a cancel (1);
    /// otherwise the program, its exit code and the first line of its standard error that is not empty.
    /// </summary>
    [[nodiscard]] std::string picker_exit_problem(std::string_view program, i32 exitCode, std::string_view errors);
}
