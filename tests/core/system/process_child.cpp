// Helper program spawned by the core::process and core::file_lock tests. The first argument selects a behaviour:
//
//   echo <words...>        print the words separated by spaces, then a newline, to stdout
//   stderr <words...>      same, to stderr
//   both                   print "out" to stdout and "err" to stderr, each followed by a newline
//   exit <code>            exit with the given code
//   copy <from> <to>       copy a file over another, relative to the current directory; exit 3 when it can't
//   build-list <file> <mode> <words...>
//                          copy <file> to where an argument "-p:ConjureBuildList=<path>" of the parent says, as a
//                          build of a game's scripts leaves its list, then do as <mode>; exit 3 when it can't
//   echo-exit <code> <words...>
//                          print the words as echo does, then exit with the given code
//   sleep <milliseconds>   sleep, then exit 0
//   args <values...>       print every remaining argument as "[value]" on its own line
//   env <name>             print the variable's value, or "<unset>"
//   envlist                print the name of every environment variable, one per line
//   cwd                    print the current directory (generic, forward slashes)
//   executable-directory <file>
//                          write core::executable_directory() to <file> as UTF-8
//   flood <bytes>          write <bytes> bytes to stdout and <bytes> bytes to stderr, interleaved
//   trickle <count> <ms>   print "line<i>" <count> times, flushing and sleeping <ms> between lines
//   stdin                  read stdin to end-of-file and print the number of bytes read
//   pid                    print the operating system's identifier of this process
//   signals                print "ignored" when SIGINT was inherited as ignored, else "default"
//   zero-write             print "before", perform a zero-length write to stdout, print "after"
//   spawn-sleeper <ms>     start this program in "sleep <ms>" mode with inherited standard
//                          streams, print "spawned" and exit at once, leaving the grandchild
//   hold-writers <mode>    keep a child's pipe writers open through wait or destruction (Windows)
//   share-writers <pid>    give hold-writers copies of both output handles, then exit (Windows)
//   detached-writers <mode> exercise run, wait or destruction with a detached pipe writer (POSIX)
//   escape-writers         leave both pipes with a descendant in a new session, then exit (POSIX)
//   fds                    print how many descriptors from 3 to 1023 are open (POSIX); print 0
//                          on Windows, where inheritance is limited to the standard handles
//   wait-for <path>        poll every 5 ms until <path> exists, then exit 0; exit 4 after 60 s
//                          so a child whose marker never appears does not linger
//   lock-hold <path> <ready> <release>
//                          core::file_lock::try_acquire(<path>, CREATE), then print "held", "busy" or
//                          "error <CODE>"; when held, create <ready>, poll every 5 ms until <release> exists,
//                          release the lock and exit 0 (exit 4 after 60 s, as wait-for does); busy exits 5 and
//                          an error exits 3
//   lock-abandon <path> <ready>
//                          take and report the lock as lock-hold does (busy exits 5, an error 3), create
//                          <ready>, then end with std::_Exit(0), which runs no destructor, so only the
//                          operating system releases the lock
//   lock-try <path>        core::file_lock::try_acquire(<path>, EXISTING), then print "acquired", "busy" or
//                          "error <CODE>" and exit 0
//   report <file> <release> [NAME]
//                          for the detached-start tests, whose child has no output to read: write "pid=<id of
//                          this process>", "cwd=<current directory>", "env=<value of NAME, or UNSET>" and, on
//                          Windows, "console=<1 when GetConsoleWindow() names a window, else 0>", one per line,
//                          to <file>.tmp and rename it to <file> (a reader never sees half a file); then poll
//                          every 5 ms until <release> exists and exit 0 (exit 4 after 30 s); exit 3 when the
//                          file cannot be written
//
// Anything else prints a usage line to stderr and exits with 2.
//
// A copy of this program can stand in for another tool (a dotnet that has no SDK or an old one, in the engine's
// and the editor's tests): when a file named like the program as the parent spelt it (argv[0]) plus ".replay"
// exists, one of its lines replaces the arguments, a mode and its words separated by single spaces, whatever the
// parent passed. A line "when <word> <mode> <words...>" applies when the parent's first argument is <word> (a
// dotnet's "build" or "--version"); otherwise the first line that does not start with "when " does.
//
// This is a test program, not engine code: the pid, zero-write, spawn-sleeper, fds and report modes need
// the operating system directly, so the platform guard below is accepted here. The lock modes link the
// static core libraries (tests/core/system/CMakeLists.txt), so the program still needs no engine DLL.

#include "conjure/core/executable_path.h"
#include "conjure/core/file_lock.h"
#include "conjure/core/log.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/process.h"

#if CONJURE_PLATFORM_WINDOWS
    #include <Windows.h>
#else
    #include <fcntl.h>
    #include <poll.h>
    #include <spawn.h>
    #include <sys/wait.h>
    #include <unistd.h>
#endif

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#if CONJURE_PLATFORM_WINDOWS
namespace {
    char **environment_entries() {
        return _environ;
    }
}
#else
extern char **environ;

namespace {
    char **environment_entries() {
        return environ;
    }
}
#endif

namespace {
    constexpr int USAGE_EXIT_CODE = 2;
    constexpr int LOCK_ERROR_EXIT_CODE = 3;
    constexpr int REPORT_ERROR_EXIT_CODE = 3;     // report: the file cannot be written or renamed
    constexpr int GIVE_UP_EXIT_CODE = 4;
    constexpr int LOCK_BUSY_EXIT_CODE = 5;

    int usage(std::string_view mode) {
        std::cerr << "conjure_process_child: unknown mode '" << mode << "'\n";
        return USAGE_EXIT_CODE;
    }

    long long parse_number(std::string_view text) {
        long long value = 0;
        std::from_chars(text.data(), text.data() + text.size(), value);
        return value;
    }

    // The words of the line of '<self>.replay' that applies to the parent's first argument 'first' (see the top of
    // the file), split at single spaces; false when there is no such file or no line applies.
    bool read_replay(const char *self, std::string_view first, std::vector<std::string> &words) {
        std::ifstream stream(std::filesystem::path(std::string(self) + ".replay"), std::ios::binary);
        if (!stream.is_open()) {
            return false;
        }
        constexpr std::string_view WHEN = "when ";
        std::string chosen = {};
        bool chosenFound = false;
        std::string fallback = {};
        bool fallbackFound = false;
        std::string line = {};
        while (std::getline(stream, line)) {
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            const std::string_view text = line;
            if (!text.starts_with(WHEN)) {
                if (!fallbackFound) {
                    fallback = line;
                    fallbackFound = true;
                }
                continue;
            }
            const std::string_view rule = text.substr(WHEN.size());
            const std::size_t space = rule.find(' ');
            if (!chosenFound && space != std::string_view::npos && rule.substr(0, space) == first) {
                chosen = std::string(rule.substr(space + 1));
                chosenFound = true;
            }
        }
        if (!chosenFound) {
            if (!fallbackFound) {
                return false;
            }
            chosen = fallback;
        }
        std::size_t start = 0;
        while (start <= chosen.size()) {
            const std::size_t space = chosen.find(' ', start);
            const std::size_t end = space == std::string::npos ? chosen.size() : space;
            words.push_back(chosen.substr(start, end - start));
            start = end + 1;
        }
        return true;
    }

    void print_joined(std::ostream &stream, const std::vector<std::string_view> &words) {
        for (std::size_t index = 0; index < words.size(); ++index) {
            if (index > 0) {
                stream << ' ';
            }
            stream << words[index];
        }
        stream << '\n';
        stream.flush();
    }

    int flood(long long bytes) {
        // Alternate between the streams in chunks so a parent reading only one of them blocks.
        const std::string chunk(4096, 'x');
        long long writtenOut = 0;
        long long writtenErr = 0;
        while (writtenOut < bytes || writtenErr < bytes) {
            if (writtenOut < bytes) {
                const long long count = std::min<long long>(static_cast<long long>(chunk.size()), bytes - writtenOut);
                std::cout.write(chunk.data(), static_cast<std::streamsize>(count));
                writtenOut += count;
            }
            if (writtenErr < bytes) {
                const long long count = std::min<long long>(static_cast<long long>(chunk.size()), bytes - writtenErr);
                std::cerr.write(chunk.data(), static_cast<std::streamsize>(count));
                writtenErr += count;
            }
        }
        std::cout.flush();
        std::cerr.flush();
        return 0;
    }

    int trickle(long long count, long long milliseconds) {
        for (long long index = 0; index < count; ++index) {
            std::cout << "line" << index << '\n';
            std::cout.flush();
            std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
        }
        return 0;
    }

    int read_stdin() {
        long long total = 0;
        char buffer[1024] = {};
        while (std::cin.read(buffer, sizeof(buffer)) || std::cin.gcount() > 0) {
            total += std::cin.gcount();
        }
        std::cout << total << '\n';
        return 0;
    }

    int print_environment_names() {
        for (char **cursor = environment_entries(); cursor != nullptr && *cursor != nullptr; ++cursor) {
            const std::string_view entry(*cursor);
            // Hidden drive-letter entries ("=C:=C:\dir") have no name worth reporting.
            if (entry.empty() || entry.front() == '=') {
                continue;
            }
            const std::size_t separator = entry.find('=');
            std::cout << entry.substr(0, separator) << '\n';
        }
        std::cout.flush();
        return 0;
    }

    int print_pid() {
#if CONJURE_PLATFORM_WINDOWS
        std::cout << GetCurrentProcessId() << '\n';
#else
        std::cout << getpid() << '\n';
#endif
        return 0;
    }

    int print_signal_disposition() {
        // The previous disposition is what this process inherited; the C library reports SIG_IGN
        // only when the parent left SIGINT ignored across the exec.
        const auto previous = std::signal(SIGINT, SIG_DFL);
        std::cout << (previous == SIG_IGN ? "ignored" : "default") << '\n';
        return 0;
    }

    int zero_write() {
        std::cout << "before\n";
        std::cout.flush();
#if CONJURE_PLATFORM_WINDOWS
        DWORD written = 0;
        WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), "", 0, &written, nullptr);
#else
        const ssize_t written = ::write(STDOUT_FILENO, "", 0);
        static_cast<void>(written);
#endif
        std::cout << "after\n";
        std::cout.flush();
        return 0;
    }

    // Starts this very program in "sleep" mode with the inherited standard streams, so the
    // grandchild keeps the parent's output pipe open after this process exits.
    int spawn_sleeper(const char *self, std::string_view milliseconds) {
        const std::string sleepMilliseconds(milliseconds);
#if CONJURE_PLATFORM_WINDOWS
        std::wstring commandLine = L"\"";
        const std::string selfText(self);
        commandLine.append(selfText.begin(), selfText.end());
        commandLine.append(L"\" sleep ");
        commandLine.append(sleepMilliseconds.begin(), sleepMilliseconds.end());

        STARTUPINFOW startupInfo = {};
        startupInfo.cb = sizeof(startupInfo);
        startupInfo.dwFlags = STARTF_USESTDHANDLES;
        startupInfo.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
        startupInfo.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
        startupInfo.hStdError = GetStdHandle(STD_ERROR_HANDLE);
        PROCESS_INFORMATION processInfo = {};
        const BOOL created = CreateProcessW(
          nullptr,
          commandLine.data(),
          nullptr,
          nullptr,
          TRUE,
          CREATE_NO_WINDOW,
          nullptr,
          nullptr,
          &startupInfo,
          &processInfo
        );
        if (!created) {
            std::cerr << "conjure_process_child: cannot spawn the sleeper (" << GetLastError() << ")\n";
            return 3;
        }
        CloseHandle(processInfo.hThread);
        CloseHandle(processInfo.hProcess);
#else
        std::string selfText(self);
        std::string mode = "sleep";
        std::string duration = sleepMilliseconds;
        char *argv[] = {selfText.data(), mode.data(), duration.data(), nullptr};
        pid_t grandchild = -1;
        const int spawnError = ::posix_spawn(&grandchild, self, nullptr, nullptr, argv, environment_entries());
        if (spawnError != 0) {
            std::cerr << "conjure_process_child: cannot spawn the sleeper (" << spawnError << ")\n";
            return 3;
        }
#endif
        std::cout << "spawned\n";
        std::cout.flush();
        return 0;
    }

#if CONJURE_PLATFORM_WINDOWS
    constexpr int SHARED_WRITERS_EXIT_CODE = 17;

    // The copies belong to the outer helper for its entire lifetime. Its exit releases them even
    // when the test's outer timeout has to stop it. Killing this inner job cannot close them.
    int share_writers(DWORD parentId) {
        HANDLE parent = OpenProcess(PROCESS_DUP_HANDLE, FALSE, parentId);
        if (parent == nullptr) {
            return REPORT_ERROR_EXIT_CODE;
        }
        for (const DWORD stream : {STD_OUTPUT_HANDLE, STD_ERROR_HANDLE}) {
            HANDLE copy = nullptr;
            const BOOL copied = DuplicateHandle(
              GetCurrentProcess(),
              GetStdHandle(stream),
              parent,
              &copy,
              0,
              FALSE,
              DUPLICATE_SAME_ACCESS
            );
            if (!copied) {
                CloseHandle(parent);
                return REPORT_ERROR_EXIT_CODE;
            }
        }
        CloseHandle(parent);
        std::cout << "out" << std::flush;
        std::cerr << "err" << std::flush;
        return SHARED_WRITERS_EXIT_CODE;
    }

    int hold_writers(const char *self, std::string_view mode) {
        conjure::core::process_desc desc = {};
        desc.executable = self;
        desc.arguments = {"share-writers", std::to_string(GetCurrentProcessId())};
        if (mode == "wait") {
            desc.timeoutSeconds = 1.0;
            const auto finished = conjure::core::process::run(desc);
            if (!finished.has_value() || !finished->timedOut || finished->exitCode != SHARED_WRITERS_EXIT_CODE) {
                return REPORT_ERROR_EXIT_CODE;
            }
            std::cout << finished->standardOutput;
            std::cerr << finished->standardError;
            return 0;
        }
        if (mode != "destroy") {
            return usage(mode);
        }

        // Observe the child's exit separately so the process destructor still owns both readers.
        const auto started = conjure::core::process::start(desc);
        if (!started.has_value()) {
            return REPORT_ERROR_EXIT_CODE;
        }
        HANDLE child = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, started->process_id());
        if (child == nullptr) {
            return REPORT_ERROR_EXIT_CODE;
        }
        DWORD code = 0;
        const bool exited = WaitForSingleObject(child, INFINITE) == WAIT_OBJECT_0 && GetExitCodeProcess(child, &code);
        CloseHandle(child);
        return exited && code == static_cast<DWORD>(SHARED_WRITERS_EXIT_CODE) ? 0 : REPORT_ERROR_EXIT_CODE;
    }
#else
    constexpr int DETACHED_WRITERS_EXIT_CODE = 17;

    // A group leader cannot call setsid(), so leave a descendant holding both captured streams.
    // Only report success after it has left the group and written to each pipe.
    int escape_writers() {
        std::array<int, 2> ready = {-1, -1};
        if (::pipe(ready.data()) != 0) {
            return REPORT_ERROR_EXIT_CODE;
        }
        const pid_t writer = ::fork();
        if (writer == 0) {
            ::close(ready[0]);
            if (::setsid() < 0 || ::write(STDOUT_FILENO, "out", 3) != 3 || ::write(STDERR_FILENO, "err", 3) != 3 ||
                ::write(ready[1], "!", 1) != 1) {
                ::_exit(REPORT_ERROR_EXIT_CODE);
            }
            ::close(ready[1]);
            // Watch only for the reader going away, including when the outer timeout kills the helper.
            // A separate backstop outlasts that timeout in case the host never reports the hangup.
            pollfd stream = {STDOUT_FILENO, 0, 0};
            const int result = ::poll(&stream, 1, 15000);
            ::_exit(result > 0 ? 0 : GIVE_UP_EXIT_CODE);
        }
        ::close(ready[1]);
        char confirmation = 0;
        const bool escaped = writer > 0 && ::read(ready[0], &confirmation, 1) == 1;
        ::close(ready[0]);
        return escaped ? DETACHED_WRITERS_EXIT_CODE : REPORT_ERROR_EXIT_CODE;
    }

    int detached_writers(const char *self, std::string_view mode) {
        conjure::core::process_desc desc = {};
        desc.executable = self;
        desc.arguments = {"escape-writers"};
        desc.timeoutSeconds = mode == "destroy" ? 0.0 : 1.0;
        const auto forward = [](const auto &finished) {
            if (!finished.has_value() || !finished->timedOut || finished->exitCode != DETACHED_WRITERS_EXIT_CODE) {
                return REPORT_ERROR_EXIT_CODE;
            }
            std::cout << finished->standardOutput;
            std::cerr << finished->standardError;
            return 0;
        };
        if (mode == "run") {
            return forward(conjure::core::process::run(desc));
        }
        auto started = conjure::core::process::start(desc);
        if (!started.has_value()) {
            return REPORT_ERROR_EXIT_CODE;
        }
        if (mode == "wait") {
            return forward(started->wait());
        }
        if (mode != "destroy") {
            return usage(mode);
        }
        // Observe the launcher's exit without reaping it or calling process::wait().
        siginfo_t information = {};
        const int status = ::waitid(P_PID, static_cast<id_t>(started->process_id()), &information, WEXITED | WNOWAIT);
        const bool exited = status == 0 && information.si_code == CLD_EXITED;
        return exited && information.si_status == DETACHED_WRITERS_EXIT_CODE ? 0 : REPORT_ERROR_EXIT_CODE;
    }
#endif

    // Descriptors beyond the standard three that this process inherited (nothing here opens any).
    int count_open_descriptors() {
        int open = 0;
#if !CONJURE_PLATFORM_WINDOWS
        constexpr int FIRST_DESCRIPTOR = 3;
        constexpr int LAST_DESCRIPTOR = 1023;
        for (int descriptor = FIRST_DESCRIPTOR; descriptor <= LAST_DESCRIPTOR; ++descriptor) {
            if (::fcntl(descriptor, F_GETFD) != -1) {
                ++open;
            }
        }
#endif
        std::cout << open << '\n';
        std::cout.flush();
        return 0;
    }

    // argv holds the narrow native encoding, which is what a std::string path is read as.
    std::filesystem::path path_argument(std::string_view text) {
        return std::filesystem::path(std::string(text));
    }

    // A marker file is the portable "go" signal: standard input is always the null device. Polls every 5 ms;
    // false after 'giveUpAfter' (60 s unless a mode says otherwise), so a child whose marker never appears does
    // not linger.
    bool marker_appeared(
      const std::filesystem::path &marker,
      std::chrono::seconds giveUpAfter = std::chrono::seconds(60)
    ) {
        const std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now() + giveUpAfter;
        while (std::chrono::steady_clock::now() < deadline) {
            std::error_code ignored = {};
            if (std::filesystem::exists(marker, ignored)) {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return false;
    }

    int wait_for(std::string_view path) {
        return marker_appeared(path_argument(path)) ? 0 : GIVE_UP_EXIT_CODE;
    }

    bool create_marker(const std::filesystem::path &marker) {
        std::ofstream stream(marker, std::ios::binary);
        return stream.is_open();
    }

    // try_acquire with CREATE, printing the outcome. 0 when 'lock' now holds the file, otherwise the exit code of
    // the lock modes for a busy file or an error.
    int acquire_for_holding(std::string_view path, conjure::core::file_lock &lock) {
        conjure::core::result<conjure::core::file_lock> acquired =
          conjure::core::file_lock::try_acquire(path_argument(path), conjure::core::file_lock_open::CREATE);
        if (!acquired.has_value()) {
            std::cout << "error " << acquired.get_error().code_name() << '\n';
            std::cout.flush();
            return LOCK_ERROR_EXIT_CODE;
        }
        if (!acquired->held()) {
            std::cout << "busy\n";
            std::cout.flush();
            return LOCK_BUSY_EXIT_CODE;
        }

        lock = std::move(*acquired);
        std::cout << "held\n";
        std::cout.flush();
        return 0;
    }

    int lock_hold(std::string_view path, std::string_view ready, std::string_view release) {
        conjure::core::file_lock lock = {};
        const int acquireExitCode = acquire_for_holding(path, lock);
        if (acquireExitCode != 0) {
            return acquireExitCode;
        }
        if (!create_marker(path_argument(ready))) {
            std::cerr << "conjure_process_child: cannot create the marker '" << ready << "'\n";
            return LOCK_ERROR_EXIT_CODE;
        }
        if (!marker_appeared(path_argument(release))) {
            return GIVE_UP_EXIT_CODE;
        }

        lock.release();
        return 0;
    }

    int lock_abandon(std::string_view path, std::string_view ready) {
        conjure::core::file_lock lock = {};
        const int acquireExitCode = acquire_for_holding(path, lock);
        if (acquireExitCode != 0) {
            return acquireExitCode;
        }
        if (!create_marker(path_argument(ready))) {
            std::cerr << "conjure_process_child: cannot create the marker '" << ready << "'\n";
            return LOCK_ERROR_EXIT_CODE;
        }

        // No destructor runs and no stream is flushed: the process ends with the lock still held.
        std::_Exit(0);
    }

    int lock_try(std::string_view path) {
        const conjure::core::result<conjure::core::file_lock> acquired =
          conjure::core::file_lock::try_acquire(path_argument(path), conjure::core::file_lock_open::EXISTING);
        if (!acquired.has_value()) {
            std::cout << "error " << acquired.get_error().code_name() << '\n';
        } else if (acquired->held()) {
            std::cout << "acquired\n";
        } else {
            std::cout << "busy\n";
        }
        std::cout.flush();
        return 0;
    }
}

namespace {
    // The detached-start tests' child: the facts a parent cannot read from a detached child's output.
    int report(std::string_view file, std::string_view release, std::string_view name) {
        std::error_code currentPathError = {};
        const std::filesystem::path current = std::filesystem::current_path(currentPathError);
        const char *value = name.empty() ? nullptr : std::getenv(std::string(name).c_str());

        const std::filesystem::path target = path_argument(file);
        std::filesystem::path temporary = target;
        temporary += ".tmp";
        {
            std::ofstream stream(temporary, std::ios::binary);
            if (!stream.is_open()) {
                return REPORT_ERROR_EXIT_CODE;
            }
#if CONJURE_PLATFORM_WINDOWS
            stream << "pid=" << GetCurrentProcessId() << '\n';
#else
            stream << "pid=" << getpid() << '\n';
#endif
            stream << "cwd=" << current.generic_string() << '\n';
            stream << "env=" << (value != nullptr ? value : "UNSET") << '\n';
#if CONJURE_PLATFORM_WINDOWS
            stream << "console=" << (GetConsoleWindow() != nullptr ? 1 : 0) << '\n';
#endif
            stream.flush();
            if (!stream) {
                return REPORT_ERROR_EXIT_CODE;
            }
        }
        std::error_code renameError = {};
        std::filesystem::rename(temporary, target, renameError);
        if (renameError) {
            return REPORT_ERROR_EXIT_CODE;
        }

        return marker_appeared(path_argument(release), std::chrono::seconds(30)) ? 0 : GIVE_UP_EXIT_CODE;
    }
}

namespace {
    // build-list: the parent's own arguments, not those of a replay, name the target.
    bool copy_build_list(const std::filesystem::path &list, int argc, char **argv) {
        constexpr std::string_view PROPERTY = "-p:ConjureBuildList=";
        for (int index = 1; index < argc; ++index) {
            const std::string_view argument = argv[index];
            if (argument.starts_with(PROPERTY)) {
                std::error_code error = {};
                std::filesystem::copy_file(
                  list,
                  path_argument(argument.substr(PROPERTY.size())),
                  std::filesystem::copy_options::overwrite_existing,
                  error
                );
                return !error;
            }
        }
        return false;
    }
}

int main(int argc, char **argv) {
    std::vector<std::string_view> arguments = {};
    for (int index = 1; index < argc; ++index) {
        arguments.emplace_back(argv[index]);
    }
    std::vector<std::string> replayed = {};
    const std::string_view firstArgument = arguments.empty() ? std::string_view() : arguments.front();
    if (argc > 0 && read_replay(argv[0], firstArgument, replayed)) {
        arguments.assign(replayed.begin(), replayed.end());
    }
    if (arguments.empty()) {
        return usage("");
    }

    if (arguments.front() == "build-list") {
        if (arguments.size() < 3) {
            return usage(arguments.front());
        }
        if (!copy_build_list(path_argument(arguments[1]), argc, argv)) {
            return REPORT_ERROR_EXIT_CODE;
        }
        arguments.erase(arguments.begin(), arguments.begin() + 2);
    }

    const std::string_view mode = arguments.front();
    const std::vector<std::string_view> rest(arguments.begin() + 1, arguments.end());

    if (mode == "log-lines") {
        CONJURE_LOG_INFO(conjure::core::LOG_CORE, "info line");
        CONJURE_LOG_WARN(conjure::core::LOG_CORE, "warning line");
        return 0;
    }
    if (mode == "echo") {
        print_joined(std::cout, rest);
        return 0;
    }
    if (mode == "stderr") {
        print_joined(std::cerr, rest);
        return 0;
    }
    if (mode == "both") {
        std::cout << "out\n";
        std::cout.flush();
        std::cerr << "err\n";
        std::cerr.flush();
        return 0;
    }
    if (mode == "exit") {
        return rest.empty() ? 0 : static_cast<int>(parse_number(rest.front()));
    }
    if (mode == "copy") {
        if (rest.size() < 2) {
            return usage(mode);
        }
        std::error_code error = {};
        std::filesystem::copy_file(
          std::filesystem::path(rest[0]),
          std::filesystem::path(rest[1]),
          std::filesystem::copy_options::overwrite_existing,
          error
        );
        return error ? 3 : 0;
    }
    if (mode == "echo-exit") {
        if (rest.empty()) {
            return usage(mode);
        }
        print_joined(std::cout, std::vector<std::string_view>(rest.begin() + 1, rest.end()));
        return static_cast<int>(parse_number(rest.front()));
    }
    if (mode == "sleep") {
        const long long milliseconds = rest.empty() ? 0 : parse_number(rest.front());
        std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
        return 0;
    }
    if (mode == "args") {
        for (const std::string_view value : rest) {
            std::cout << '[' << value << "]\n";
        }
        std::cout.flush();
        return 0;
    }
    if (mode == "env") {
        const char *value = rest.empty() ? nullptr : std::getenv(std::string(rest.front()).c_str());
        std::cout << (value != nullptr ? value : "<unset>") << '\n';
        return 0;
    }
    if (mode == "envlist") {
        return print_environment_names();
    }
    if (mode == "executable-directory") {
        if (rest.empty()) {
            return usage(mode);
        }
        const std::u8string text = conjure::core::executable_directory().u8string();
        std::ofstream stream(std::filesystem::path(rest.front()), std::ios::binary | std::ios::trunc);
        stream.write(reinterpret_cast<const char *>(text.data()), static_cast<std::streamsize>(text.size()));
        return stream.good() ? 0 : 3;
    }
    if (mode == "cwd") {
        std::error_code ignored = {};
        std::cout << std::filesystem::current_path(ignored).generic_string() << '\n';
        return 0;
    }
    if (mode == "flood") {
        return flood(rest.empty() ? 0 : parse_number(rest.front()));
    }
    if (mode == "trickle") {
        const long long count = rest.empty() ? 0 : parse_number(rest[0]);
        const long long milliseconds = rest.size() < 2 ? 0 : parse_number(rest[1]);
        return trickle(count, milliseconds);
    }
    if (mode == "stdin") {
        return read_stdin();
    }
    if (mode == "pid") {
        return print_pid();
    }
    if (mode == "signals") {
        return print_signal_disposition();
    }
    if (mode == "zero-write") {
        return zero_write();
    }
    if (mode == "spawn-sleeper") {
        return spawn_sleeper(argv[0], rest.empty() ? "60000" : rest.front());
    }
#if CONJURE_PLATFORM_WINDOWS
    if (mode == "share-writers") {
        return rest.empty() ? usage(mode) : share_writers(static_cast<DWORD>(parse_number(rest.front())));
    }
    if (mode == "hold-writers") {
        return rest.empty() ? usage(mode) : hold_writers(argv[0], rest.front());
    }
#else
    if (mode == "escape-writers") {
        return escape_writers();
    }
    if (mode == "detached-writers") {
        return rest.empty() ? usage(mode) : detached_writers(argv[0], rest.front());
    }
#endif
    if (mode == "fds") {
        return count_open_descriptors();
    }
    if (mode == "wait-for") {
        return rest.empty() ? usage(mode) : wait_for(rest.front());
    }
    if (mode == "lock-hold") {
        return rest.size() < 3 ? usage(mode) : lock_hold(rest[0], rest[1], rest[2]);
    }
    if (mode == "lock-abandon") {
        return rest.size() < 2 ? usage(mode) : lock_abandon(rest[0], rest[1]);
    }
    if (mode == "lock-try") {
        return rest.empty() ? usage(mode) : lock_try(rest.front());
    }
    if (mode == "report") {
        return rest.size() < 2 ? usage(mode) : report(rest[0], rest[1], rest.size() < 3 ? "" : rest[2]);
    }
    return usage(mode);
}
