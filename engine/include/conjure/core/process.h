#pragma once

#include "conjure/core/api.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <filesystem>
#include <functional>
#include <memory>
#include <stop_token>
#include <string>
#include <utility>
#include <vector>

// Child processes, the operating system's identifier of the calling process (current_process_id), whether another one
// runs (is_process_running) and the name of the computer (computer_name).
//
//   process_desc desc = {};
//   desc.executable = "dotnet";
//   desc.arguments = {"build", "Game.csproj"};
//   desc.timeoutSeconds = 120.0;
//   result<process_result> built = process::run(desc);
//
// Arguments are passed as an array, never through a shell, so callers do not quote anything; the
// Windows backend applies the MSVCRT quoting rules so the child's argv matches exactly. Windows would
// run a .bat or .cmd executable through cmd.exe, which re-parses the arguments, so such an executable is
// INVALID_ARGUMENT (start cmd.exe explicitly instead, whose own parsing then applies to the arguments,
// so pass it only trusted text); a NUL character in the executable, an argument or the environment is
// INVALID_ARGUMENT on every platform. Standard output and standard error are drained concurrently while
// the child runs, so a child producing large amounts of output on both streams never deadlocks. The
// child's standard input is the null device.

namespace conjure::core {

    /// <summary>
    /// The longest folder, in UTF-16 code units without a trailing separator, that Windows starts a program in
    /// (MAX_PATH without the separator and the terminator). The extended-length form does not lift this limit.
    /// </summary>
    inline constexpr usize MAX_WINDOWS_WORKING_DIRECTORY = 258;

    /// <summary>
    /// False when 'directory' is too long to be the working directory of a program: on Windows, when its absolute form
    /// has more than MAX_WINDOWS_WORKING_DIRECTORY characters. Always true on Linux and macOS. Whether the folder
    /// exists is not checked. For work that needs a tool to run there and should say so before it starts.
    /// </summary>
    [[nodiscard]] CONJURE_API bool can_start_process_in(const std::filesystem::path &directory);

    /// <summary>
    /// Everything needed to launch a child process.
    /// </summary>
    struct process_desc {
        /// <summary>
        /// An explicit program path, or a bare name. Windows searches beside the parent program,
        /// then absolute entries in its inherited PATH for a bare name. For an explicit path
        /// Windows tries the named file first, then the same path with .exe appended.
        /// POSIX searches the inherited PATH for a bare name.
        /// A relative path is resolved against the parent's current directory, not against
        /// workingDirectory. On Windows a .bat or .cmd file (any case, also
        /// spelt with trailing dots or spaces) is INVALID_ARGUMENT because cmd.exe would re-parse
        /// the arguments; a NUL character is INVALID_ARGUMENT everywhere.
        /// </summary>
        std::string executable = {};

        /// <summary>
        /// argv[1..] of the child, unquoted. An argument containing a NUL character is
        /// INVALID_ARGUMENT.
        /// </summary>
        std::vector<std::string> arguments = {};

        /// <summary>
        /// Current directory of the child. Empty inherits the parent's. Must exist, and is UNSUPPORTED when
        /// can_start_process_in() refuses it.
        /// </summary>
        std::filesystem::path workingDirectory = {};

        /// <summary>
        /// Variables added to, or overriding, the inherited environment. A pair with an empty
        /// value removes the variable. Names are case-insensitive on Windows; an empty name, one
        /// containing '=' or a NUL character in a name or value is INVALID_ARGUMENT.
        /// </summary>
        std::vector<std::pair<std::string, std::string>> environment = {};

        /// <summary>
        /// Capture the child's standard output into process_result::standardOutput. When false
        /// the child inherits the parent's standard output.
        /// </summary>
        bool captureStdout = true;

        /// <summary>
        /// Capture the child's standard error into process_result::standardError. When false
        /// the child inherits the parent's standard error.
        /// </summary>
        bool captureStderr = true;

        /// <summary>
        /// Send the child's standard error into the standard output stream so the two are
        /// interleaved in process_result::standardOutput. Requires captureStdout.
        /// </summary>
        bool mergeStderr = false;

        /// <summary>
        /// Wall-clock deadline for the child to exit and its captured output to close. At the
        /// deadline the child and reachable descendants are killed and process_result::timedOut
        /// is set. The readers have up to 250 ms more to drain the pipes before capture stops,
        /// even if a detached process keeps a pipe open.
        /// Zero means no limit. The value must be finite and non-negative. Values above
        /// process::MAX_TIMEOUT_SECONDS are clamped.
        /// </summary>
        f64 timeoutSeconds = 0;

        /// <summary>
        /// Require a private job or process group. Stop its remaining members on normal exit too,
        /// and bound the final drain even if a detached writer keeps a pipe open.
        /// </summary>
        bool superviseTree = false;

        /// <summary>
        /// Optional launch guard called synchronously by start(). True refuses launch with CANCELLED.
        /// Windows checks again while the new process is still suspended.
        /// </summary>
        std::function<bool()> cancelLaunch = {};
    };

    /// <summary>
    /// Everything needed to launch a detached child process with process::start_detached(). Same as
    /// process_desc, except that it has no output capture, standard error merge or timeout.
    /// </summary>
    struct process_detached_desc {
        /// <summary>
        /// An explicit program path, or a bare name. Windows searches beside the parent program,
        /// then absolute entries in its inherited PATH for a bare name. For an explicit path
        /// Windows tries the named file first, then the same path with .exe appended.
        /// POSIX searches the inherited PATH for a bare name.
        /// A relative path is resolved against the parent's current directory, not against
        /// workingDirectory. On Windows a .bat or .cmd file (any case, also
        /// spelt with trailing dots or spaces) is INVALID_ARGUMENT because cmd.exe would re-parse
        /// the arguments; a NUL character is INVALID_ARGUMENT everywhere. On Windows a bare name
        /// resolves to name.exe only, so a launcher that PATH offers as a script is refused: Visual
        /// Studio Code's code command is bin\code.cmd, and a caller passes Code.exe, in the folder
        /// above bin, instead.
        /// </summary>
        std::string executable = {};

        /// <summary>
        /// argv[1..] of the child, unquoted. An argument containing a NUL character is
        /// INVALID_ARGUMENT.
        /// </summary>
        std::vector<std::string> arguments = {};

        /// <summary>
        /// Current directory of the child. Empty inherits the parent's. Must exist, and is UNSUPPORTED when
        /// can_start_process_in() refuses it.
        /// </summary>
        std::filesystem::path workingDirectory = {};

        /// <summary>
        /// Variables added to, or overriding, the inherited environment. A pair with an empty
        /// value removes the variable. Names are case-insensitive on Windows; an empty name, one
        /// containing '=' or a NUL character in a name or value is INVALID_ARGUMENT.
        /// </summary>
        std::vector<std::pair<std::string, std::string>> environment = {};
    };

    /// <summary>
    /// What a finished child produced.
    /// </summary>
    struct process_result {
        /// <summary>
        /// The child's exit code. process::KILLED_EXIT_CODE when it was killed by kill() or by
        /// the timeout, and also when the exit status could not be obtained (POSIX: the host
        /// ignores SIGCHLD or reaped the child itself); on POSIX a death by another signal reports
        /// the negated signal number.
        /// A child that exited on its own keeps its code even when the timeout later kills the
        /// descendants it left behind (timedOut is set in that case too).
        /// </summary>
        i32 exitCode = 0;

        /// <summary>
        /// Captured standard output not yet consumed through read_output(), byte for byte.
        /// </summary>
        std::string standardOutput = {};

        /// <summary>
        /// Captured standard error not yet consumed through read_error(), byte for byte.
        /// </summary>
        std::string standardError = {};

        /// <summary>
        /// True if the deadline elapsed waiting for the child or for its output pipes to close.
        /// </summary>
        bool timedOut = false;

        /// <summary>
        /// Seconds between the launch and the child's exit as observed by wait().
        /// </summary>
        f64 elapsedSeconds = 0;
    };

    /// <summary>
    /// A child process started by start(), or run to completion by run(). Move-only. Destroying a
    /// process that was not waited for terminates the child and its reachable descendants.
    /// Destruction stops capture without waiting for a detached process to close its output.
    ///
    /// Threading: read_output(), read_error(), is_running() and kill() may be called from any
    /// thread, including while another thread blocks in wait(). start(), wait() and destruction
    /// belong to one thread at a time.
    /// </summary>
    class CONJURE_API process {
        private:
            class state;
            std::unique_ptr<state> mState{};

        public:
            /// <summary>
            /// Exit code reported for a child killed by kill() or by the timeout, and for a child
            /// whose exit status was lost (POSIX: SIGCHLD ignored by the host, or the child reaped
            /// elsewhere), so a lost status never reads as success.
            /// </summary>
            static constexpr i32 KILLED_EXIT_CODE = -1;

            /// <summary>
            /// Largest timeout honoured (about 31 years); larger finite values are clamped to it.
            /// </summary>
            static constexpr f64 MAX_TIMEOUT_SECONDS = 1.0e9;

        public:
            process();
            ~process();

            process(const process &) = delete;
            process &operator=(const process &) = delete;

            process(process &&other) noexcept;
            process &operator=(process &&other) noexcept;

        public:
            /// <summary>
            /// Starts the child and blocks until it exits or the timeout kills it. Fails with
            /// INVALID_ARGUMENT for an inconsistent description, NOT_FOUND when the executable
            /// or working directory does not exist, UNSUPPORTED when the working directory is too long
            /// for Windows, PERMISSION_DENIED or BACKEND_FAILURE when the
            /// operating system refuses to start it. A non-zero exit code is not an error.
            /// A stop requested through 'stop' from any thread, before the start or at any time after it, ends the
            /// call soon: the child and its reachable descendants are killed as by kill().
            /// </summary>
            [[nodiscard]] static result<process_result> run(const process_desc &desc, const std::stop_token &stop = {});

            /// <summary>
            /// Starts the child and returns immediately. Same failures as run().
            /// </summary>
            [[nodiscard]] static result<process> start(const process_desc &desc);

            /// <summary>
            /// Starts the program and returns its process id without keeping a link to it. The child
            /// is not captured, waited for, nor killed by this process. Same failures as run(). May be
            /// called from any thread.
            ///
            /// Windows: the child inherits no handle. It leaves this process's job object when the job
            /// allows breakaway (otherwise it stays in the job and ends with it). It gets no console
            /// window, so a console program, a terminal editor such as nvim among them, runs hidden and
            /// writes to a console of its own that nobody sees; a GUI program such as Code.exe shows
            /// its window as usual.
            ///
            /// POSIX: the child's standard streams are the null device. Every other descriptor is
            /// closed where the C library can do it (posix_spawn_file_actions_addclosefrom_np, glibc
            /// 2.34 and later; POSIX_SPAWN_CLOEXEC_DEFAULT on macOS); elsewhere (older glibc, musl)
            /// only the close-on-exec descriptors stay out, as for start(). The child runs in its own
            /// session where the C library offers POSIX_SPAWN_SETSID (glibc 2.26 and later, macOS). A
            /// child that exited stays a zombie until the next start_detached() call reaps it, so at
            /// most one zombie remains per child launched.
            /// </summary>
            [[nodiscard]] static result<u32> start_detached(const process_detached_desc &desc);

            /// <summary>
            /// True while the child has not exited and wait() has not been called.
            /// </summary>
            [[nodiscard]] bool is_running() const noexcept;

            /// <summary>
            /// Blocks until the child exits and its captured output is drained, or the timeout
            /// stops the child and reachable descendants. Returns the child's exit code and
            /// the output not yet consumed by read_output() / read_error(). Without a timeout a
            /// descendant that inherited the output pipe delays the return until it closes it.
            /// After a timeout it returns the bytes captured during the run and up to 250 ms of
            /// final draining, even if a detached descendant keeps writing.
            /// Fails with INVALID_STATE when the process was never started or wait() was already
            /// called.
            /// </summary>
            [[nodiscard]] result<process_result> wait();

            /// <summary>
            /// Kills the child and reachable descendants, including those that outlived the
            /// child itself. No-op once wait() returned. wait() still has to be called to
            /// collect the result.
            /// </summary>
            void kill() noexcept;

            /// <summary>
            /// Appends the standard output captured since the previous call and returns the
            /// number of bytes appended. Never blocks.
            /// </summary>
            usize read_output(std::string &out);

            /// <summary>
            /// Appends the standard error captured since the previous call and returns the
            /// number of bytes appended. Never blocks.
            /// </summary>
            usize read_error(std::string &out);

            /// <summary>
            /// The operating system's identifier of the child, 0 when not started.
            /// </summary>
            [[nodiscard]] u32 process_id() const noexcept;
    };

    /// <summary>
    /// Soft limit on open files for this process, or zero if unknown. Linux first tries once to raise
    /// the limit to the hard one. Windows has no such descriptor limit on native handles and returns
    /// the maximum u64. Leave room for other users, including saves and the editor's tools.
    /// </summary>
    [[nodiscard]] CONJURE_API u64 open_file_limit() noexcept;

    /// <summary>
    /// The operating system's identifier of the calling process (GetCurrentProcessId / getpid).
    /// </summary>
    [[nodiscard]] CONJURE_API u32 current_process_id() noexcept;

    /// <summary>
    /// Whether a process with the identifier 'processId' runs on this computer now, whoever started it. The system
    /// gives the identifier of one that ended to a later one, so true does not say that it is the same. False for 0
    /// and for a number no process can have.
    /// </summary>
    [[nodiscard]] CONJURE_API bool is_process_running(u32 processId) noexcept;

    /// <summary>
    /// The computer's own name in UTF-8, which tells it from others that share a folder with it (the DNS host name of
    /// GetComputerNameExW / gethostname). "" when the system does not tell. A Linux under Windows (WSL) has the name
    /// of its Windows.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string computer_name();
}
