#pragma once

#include "conjure/platform/window.h"

#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <array>
#include <string_view>

// Process-wide GLFW state (docs/design/11_platform.md P7, 3.3 step 1): GLFW is initialised once by
// the first acquire(), a reference count tracks live glfw windows and glfwTerminate() runs when the
// last one releases. The error callback installed before glfwInit() routes every GLFW error to
// LOG_PLATFORM (an ERROR, or DEBUG for a code an expected_error_scope names) and keeps the last error so
// make_error messages can quote it. Main thread only.

namespace conjure::platform::glfw {

    class glfw_window;

    /// <summary>
    /// Takes one reference. The first reference installs the error callback, applies the init hints
    /// (GLFW_PLATFORM from the display server hint on Linux, GLFW_COCOA_CHDIR_RESOURCES off) and
    /// calls glfwInit(); failure is INIT_FAILED with GLFW's error text and takes no reference.
    /// </summary>
    [[nodiscard]] core::result<void> acquire(display_server_hint displayServer);

    /// <summary>
    /// Drops one reference; the last one terminates GLFW. Asserts when nothing was acquired.
    /// </summary>
    void release() noexcept;

    /// <summary>
    /// Live references (glfw windows plus windows being created).
    /// </summary>
    [[nodiscard]] u32 reference_count() noexcept;

    /// <summary>
    /// Forgets the last recorded error so a following call can be checked with last_error_code().
    /// </summary>
    void clear_last_error() noexcept;

    /// <summary>
    /// GLFW error code of the most recent error since clear_last_error(), GLFW_NO_ERROR when none.
    /// </summary>
    [[nodiscard]] int last_error_code() noexcept;

    /// <summary>
    /// Description of the most recent error since clear_last_error(); empty when none.
    /// </summary>
    [[nodiscard]] std::string_view last_error_text() noexcept;

    /// <summary>
    /// "name (0x....): description" of the last error, or "no GLFW error recorded".
    /// </summary>
    [[nodiscard]] std::string_view last_error_summary() noexcept;

    /// <summary>
    /// The enumerator name of a GLFW error code ("GLFW_PLATFORM_ERROR"), "GLFW_UNKNOWN_ERROR" otherwise.
    /// </summary>
    [[nodiscard]] std::string_view error_name(int code) noexcept;

    /// <summary>
    /// A GLFW call with a failure that its caller handles and reports in its own words.
    /// </summary>
    enum class expected_failure : u8 {
        CURSOR_MODE,       // glfwSetInputMode(GLFW_CURSOR): the display server lacks the mode
        CURSOR_SHAPE,      // glfwCreateStandardCursor: the desktop's cursor theme lacks the shape
        CLIPBOARD_TEXT,    // glfwGetClipboardString: the clipboard holds no text (it is empty, or holds a picture)
    };

    /// <summary>
    /// The GLFW error codes that are that failure of the call; a call with one such code names it twice. Every other
    /// code of the same call stays an ERROR: a clipboard that cannot be opened reports GLFW_PLATFORM_ERROR, not the
    /// GLFW_FORMAT_UNAVAILABLE of one that holds no text (code sweep F284).
    /// </summary>
    [[nodiscard]] std::array<int, 2> expected_error_codes(expected_failure call) noexcept;

    /// <summary>
    /// While a scope lives, a GLFW error with one of its codes is a failure its caller handles and reports in its own
    /// words (a cursor shape the desktop's theme lacks, a cursor mode the display server lacks, a clipboard that
    /// holds no text): the error callback still records it for last_error_code() but logs it at DEBUG instead of
    /// ERROR. Every other code still logs an ERROR. Scopes nest, an inner one adding its codes to the outer ones',
    /// and end in reverse order (asserted).
    /// </summary>
    class expected_error_scope {
        private:
            std::array<int, 2> mCodes = {};
            const expected_error_scope *mOuter = nullptr;

        public:
            explicit expected_error_scope(expected_failure call) noexcept;
            explicit expected_error_scope(int code) noexcept;
            expected_error_scope(int code, int otherCode) noexcept;
            ~expected_error_scope();

            expected_error_scope(const expected_error_scope &) = delete;
            expected_error_scope &operator=(const expected_error_scope &) = delete;

        public:
            /// <summary>
            /// True when this scope or one it is nested in names the code; never for GLFW_NO_ERROR.
            /// </summary>
            [[nodiscard]] bool expects(int code) const noexcept;
    };

    /// <summary>
    /// True while a live expected_error_scope names the code: the error callback logs that error at DEBUG.
    /// </summary>
    [[nodiscard]] bool error_expected(int code) noexcept;

    /// <summary>
    /// The window that receives the process-wide joystick and monitor callbacks (the single live
    /// window in v1); nullptr when none is alive.
    /// </summary>
    void set_active_window(glfw_window *window) noexcept;
    [[nodiscard]] glfw_window *active_window() noexcept;

    /// <summary>
    /// One window's claim on set_fullscreen_extras (glfw_native.h), whose effects belong to the process while any
    /// number of glfw windows may want them: the first claim turns them on and the last release turns them off, so
    /// one window leaving fullscreen keeps them on for another that is still fullscreen. A window holds at most one
    /// claim, while it is borderless fullscreen, shown and not minimised. Releasing with no claim asserts.
    /// </summary>
    void claim_fullscreen_extras() noexcept;
    void release_fullscreen_extras() noexcept;

    /// <summary>
    /// The claims claim_fullscreen_extras holds now; the extras are on exactly while it is above zero.
    /// </summary>
    [[nodiscard]] u32 fullscreen_extras_claims() noexcept;

    /// <summary>
    /// glfwGetVersionString(): compile-time version and platform list; callable before glfwInit().
    /// </summary>
    [[nodiscard]] std::string_view version_string() noexcept;

    /// <summary>
    /// The name of the platform GLFW chose at init ("Win32", "Cocoa", "Wayland", "X11", "Null").
    /// Valid only while a reference is held; glfwGetPlatform() errors before glfwInit().
    /// </summary>
    [[nodiscard]] std::string_view platform_name() noexcept;
}
