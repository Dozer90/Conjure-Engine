#pragma once

#include "conjure/core/api.h"
#include "conjure/core/types.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The system's file and folder picker. pick() WAITS for the person, as Unity's file panels do: the caller's
// frame stands still until the dialog closes, so Play and AI requests wait with it. Paths are UTF-8 both ways.
// Windows shows its own IFileOpenDialog, owned by the window; Linux runs zenity, or kdialog without it, through
// core::process (an argument list, never a shell) on a thread of its own, tied to the window on X11 (on Wayland the
// desktop places it). Both keep the window answering the desktop meanwhile, dropping the input that arrives but for
// the newest pointer move. macOS (no backend yet), a Linux desktop with neither program and a window of the null
// backend (headless runs) have none, and the editor makes none for a windowed --exec or --export run. Paths come
// back with '/'. Main thread only.

namespace conjure::platform {

    class window;

    /// <summary>
    /// What a dialog picks: an existing file or an existing folder.
    /// </summary>
    enum class file_picker_kind : u8 {
        OPEN_FILE = 0,      // an existing file
        PICK_FOLDER         // an existing folder
    };

    /// <summary>
    /// One entry of the dialog's file-type list: its name and its extensions, without dots and a space apart ("png
    /// jpg"); "*" takes any file.
    /// </summary>
    struct file_picker_filter {
        std::string name = {};
        std::string extensions = {};
    };

    /// <summary>
    /// What a dialog asks for. An empty folder is the system's choice (kdialog's: the working folder), as is one
    /// that does not exist; a relative one is taken against the working folder.
    /// </summary>
    struct file_picker_request {
        file_picker_kind kind = file_picker_kind::OPEN_FILE;
        std::vector<file_picker_filter> filters = {};   // files only; the first is chosen as it opens
        std::string folder = {};                        // where it opens
    };

    /// <summary>
    /// The system's file and folder picker of one window (the window must outlive it): pick() shows a dialog and waits.
    /// </summary>
    class CONJURE_API file_picker final {
        private:
            window *mOwner = nullptr;
            std::string mProgram = {};      // Linux: "zenity" or "kdialog"
            std::string mReason = {};       // why there is no picker; empty when there is one

        public:
            /// <summary>
            /// Finds the system's picker for 'owner' (on Linux, zenity or kdialog on PATH).
            /// </summary>
            explicit file_picker(window &owner);

        public:
            /// <summary>
            /// "" when a dialog can be shown; otherwise why not, as a sentence for the person.
            /// </summary>
            [[nodiscard]] std::string_view unavailable_reason() const noexcept {
                return mReason;
            }

            /// <summary>
            /// True when pick() can show a dialog: unavailable_reason() is empty.
            /// </summary>
            [[nodiscard]] bool available() const noexcept {
                return mReason.empty();
            }

            /// <summary>
            /// Shows the dialog and waits until the person closes it: the chosen path, or nullopt for a cancel, a
            /// picker that is not available, and (each logged) a dialog that could not be shown, a picker program
            /// that failed or a path given back that does not exist.
            /// </summary>
            [[nodiscard]] std::optional<std::string> pick(const file_picker_request &request);
    };
}
