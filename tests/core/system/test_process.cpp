#include "conjure/testing/doctest.h"

#include "conjure/testing/assert_capture.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/spin.h"
#include "conjure/testing/temp_directory.h"

#include "system_test_support.h"

#include "conjure/core/platform_detect.h"
#include "conjure/core/process.h"
#include "core/jobs/thread_name.h"
#include "core/system/system_internal.h"

// current_process_id is compared with the operating system's own answer.
// The detached-start cases wait for their children with the operating system's own calls.
#if CONJURE_PLATFORM_WINDOWS
    #include <Windows.h>
#else
    #include <sys/resource.h>
    #include <sys/types.h>
    #include <sys/wait.h>
    #include <unistd.h>
#endif

#include <array>
#include <atomic>
#include <barrier>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <semaphore>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::core;

// The conjure_process_child helpers system_test_support.h declares.
namespace process_child_support {
    const std::filesystem::path &child_path() {
        static const std::filesystem::path CHILD_PATH = CONJURE_PROCESS_CHILD_PATH;
        return CHILD_PATH;
    }

    process_desc child(std::vector<std::string> arguments) {
        process_desc desc = {};
        desc.executable = child_path().generic_string();
        desc.arguments = std::move(arguments);
        return desc;
    }

    std::string without_carriage_returns(std::string text) {
        std::erase(text, '\r');
        return text;
    }
}

using process_child_support::child;
using process_child_support::child_path;
using process_child_support::without_carriage_returns;

namespace {
    using steady_clock = std::chrono::steady_clock;

    // Linux children shed inherited descriptors only when the backend can add a closefrom action
    // (system_internal.h); an older C library keeps the limitation documented in
    // engine/src/core/system/README.md.
    constexpr bool CHILDREN_INHERIT_ONLY_STANDARD_STREAMS =
      CONJURE_PLATFORM_LINUX == 0 || CONJURE_SPAWN_CLOSEFROM_AVAILABLE == 1;

    // process_desc arguments are UTF-8.
    std::string utf8_of(const std::filesystem::path &path) {
        const std::u8string text = path.u8string();
        return std::string(reinterpret_cast<const char *>(text.data()), text.size());
    }

    f64 seconds_since(steady_clock::time_point start) {
        return std::chrono::duration<f64>(steady_clock::now() - start).count();
    }

    bool all_x(const std::string &text) {
        for (const char character : text) {
            if (character != 'x') {
                return false;
            }
        }
        return true;
    }

    // The calling process's identifier, asked of the operating system directly.
    u32 operating_system_process_id() {
#if CONJURE_PLATFORM_WINDOWS
        return static_cast<u32>(GetCurrentProcessId());
#else
        return static_cast<u32>(getpid());
#endif
    }

    // Polls until the child itself has exited (its grandchildren may live on).
    void wait_until_exited(const process &running) {
        const steady_clock::time_point begin = steady_clock::now();
        while (running.is_running() && seconds_since(begin) < 30.0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        REQUIRE_FALSE(running.is_running());
    }

    // Changes the test process's current directory for one scope.
    class scoped_current_path {
        private:
            std::filesystem::path mPrevious = {};

        public:
            explicit scoped_current_path(const std::filesystem::path &directory) {
                std::error_code ignored = {};
                mPrevious = std::filesystem::current_path(ignored);
                std::filesystem::current_path(directory, ignored);
                REQUIRE_FALSE(static_cast<bool>(ignored));
            }

            ~scoped_current_path() {
                std::error_code ignored = {};
                std::filesystem::current_path(mPrevious, ignored);
            }

            scoped_current_path(const scoped_current_path &) = delete;
            scoped_current_path &operator=(const scoped_current_path &) = delete;
    };

    // A process_detached_desc that runs conjure_process_child with 'arguments'.
    process_detached_desc detached_child(std::vector<std::string> arguments) {
        process_detached_desc desc = {};
        desc.executable = child_path().generic_string();
        desc.arguments = std::move(arguments);
        return desc;
    }

    // The "name=value" lines conjure_process_child's report mode wrote to 'file'. The child renames the file into
    // place whole, but on Windows the name can be visible a moment before the file can be opened (the rename, or
    // a virus scanner, still holds it), so the read is retried until it yields the lines. Empty when it did not
    // within 30 s.
    std::map<std::string, std::string> wait_for_report(const std::filesystem::path &file) {
        const steady_clock::time_point begin = steady_clock::now();
        std::map<std::string, std::string> fields = {};
        while (fields.empty() && seconds_since(begin) < 30.0) {
            std::ifstream stream(file, std::ios::binary);
            std::string line = {};
            while (std::getline(stream, line)) {
                const std::size_t separator = line.find('=');
                if (separator != std::string::npos) {
                    fields[line.substr(0, separator)] = line.substr(separator + 1);
                }
            }
            if (fields.empty()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        }
        return fields;
    }

    // Owns one detached child for a test case. Its destructor, which also runs when a REQUIRE fails, writes the
    // release file the child's report mode waits for, then waits until the child has exited, so no detached
    // child outlives its case: through OpenProcess(SYNCHRONIZE) on Windows (bounded to 10 s), through waitpid on
    // POSIX, where the test process is the child's parent (start_detached's reaper later drops the pid on
    // ECHILD). kill(pid, 0) would not do: an unreaped zombie still answers it.
    class detached_child_guard {
        private:
            std::filesystem::path mRelease = {};
            u32 mProcessId = 0;

        public:
            explicit detached_child_guard(std::filesystem::path release) :
                mRelease(std::move(release)) {}

            ~detached_child_guard() {
#if CONJURE_PLATFORM_WINDOWS
                HANDLE handle = nullptr;
                if (mProcessId != 0) {
                    handle = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(mProcessId));
                }
#endif
                {
                    std::ofstream marker(mRelease, std::ios::binary);
                }
#if CONJURE_PLATFORM_WINDOWS
                if (handle != nullptr) {
                    WaitForSingleObject(handle, 10000);
                    CloseHandle(handle);
                }
#else
                if (mProcessId != 0) {
                    int status = 0;
                    ::waitpid(static_cast<pid_t>(mProcessId), &status, 0);
                }
#endif
            }

            detached_child_guard(const detached_child_guard &) = delete;
            detached_child_guard &operator=(const detached_child_guard &) = delete;

        public:
            // The path the child's report mode waits for, as an argument.
            [[nodiscard]] std::string release_argument() const {
                return utf8_of(mRelease);
            }

            // The child to wait for, once start_detached returned its id.
            void adopt(u32 processId) noexcept {
                mProcessId = processId;
            }
    };
}

TEST_SUITE("core/process") {

    TEST_CASE("regression - F207 F602 F722 default console logging omits colour on both captured pipes") {
        process_desc desc = child({"log-lines"});
        desc.environment = {{"NO_COLOR", ""}};
        const auto finished = process::run(desc);
        CONJURE_REQUIRE_OK(finished);
        CHECK(finished->exitCode == 0);
        CHECK(finished->standardOutput.find("info line") != std::string::npos);
        CHECK(finished->standardError.find("warning line") != std::string::npos);
        CHECK(finished->standardOutput.find('\x1b') == std::string::npos);
        CHECK(finished->standardError.find('\x1b') == std::string::npos);
    }

    TEST_CASE("process - run captures standard output and reports exit code zero") {
        const result<process_result> finished = process::run(child({"echo", "hello", "world"}));

        REQUIRE(finished.has_value());
        CHECK(without_carriage_returns(finished->standardOutput) == "hello world\n");
        CHECK(finished->standardError.empty());
        CHECK(finished->exitCode == 0);
        CHECK_FALSE(finished->timedOut);
        CHECK(finished->elapsedSeconds >= 0.0);
    }

    TEST_CASE("process - run captures standard error separately from standard output") {
        const result<process_result> finished = process::run(child({"both"}));

        REQUIRE(finished.has_value());
        CHECK(without_carriage_returns(finished->standardOutput) == "out\n");
        CHECK(without_carriage_returns(finished->standardError) == "err\n");
    }

    TEST_CASE("process - mergeStderr interleaves standard error into standard output") {
        process_desc desc = child({"both"});
        desc.mergeStderr = true;
        const result<process_result> finished = process::run(desc);

        REQUIRE(finished.has_value());
        CHECK(without_carriage_returns(finished->standardOutput) == "out\nerr\n");
        CHECK(finished->standardError.empty());
    }

    TEST_CASE("process - a child that writes nothing yields empty strings") {
        const result<process_result> finished = process::run(child({"exit", "0"}));

        REQUIRE(finished.has_value());
        CHECK(finished->standardOutput.empty());
        CHECK(finished->standardError.empty());
    }

    TEST_CASE("process - exit codes are reported and are not errors") {
        const result<process_result> fortyTwo = process::run(child({"exit", "42"}));
        REQUIRE(fortyTwo.has_value());
        CHECK(fortyTwo->exitCode == 42);
        CHECK_FALSE(fortyTwo->timedOut);

        const result<process_result> one = process::run(child({"exit", "1"}));
        REQUIRE(one.has_value());
        CHECK(one->exitCode == 1);

        // The helper exits with 2 for an unknown mode and explains on stderr.
        const result<process_result> usage = process::run(child({"no-such-mode"}));
        REQUIRE(usage.has_value());
        CHECK(usage->exitCode == 2);
        CHECK(usage->standardError.find("no-such-mode") != std::string::npos);
    }

    TEST_CASE("process - arguments survive the round trip through the operating system") {
        const std::vector<std::string> tricky = {
            "plain",
            "with space",
            "two  spaces",
            "tab\there",
            "",
            "quote\"inside",
            "back\\slash",
            "trailing\\",
            "two trailing\\\\",
            "both \"quoted\" \\ mix",
            "\\\"",
            "\"",
            "ends with quote\"",
            "c:\\path with space\\file.txt",
            "--flag=value",
            "%PATH%",
            "$HOME",
            "a&b|c>d<e^f",
        };
        std::vector<std::string> arguments = {"args"};
        arguments.insert(arguments.end(), tricky.begin(), tricky.end());

        std::string expected = {};
        for (const std::string &value : tricky) {
            expected += "[" + value + "]\n";
        }

        const result<process_result> finished = process::run(child(arguments));
        REQUIRE(finished.has_value());
        CHECK(finished->exitCode == 0);
        CHECK(without_carriage_returns(finished->standardOutput) == expected);
    }

    TEST_CASE("process - environment overrides are visible to the child and inherited variables remain") {
        process_desc desc = child({"env", "CONJURE_TEST_VARIABLE"});
        desc.environment = {{"CONJURE_TEST_VARIABLE", "hello from parent"}};
        const result<process_result> finished = process::run(desc);
        REQUIRE(finished.has_value());
        CHECK(without_carriage_returns(finished->standardOutput) == "hello from parent\n");

        // Overriding one variable must not drop the rest of the environment.
        process_desc inherited = child({"env", "PATH"});
        inherited.environment = {{"CONJURE_TEST_VARIABLE", "set"}};
        const result<process_result> withPath = process::run(inherited);
        REQUIRE(withPath.has_value());
        CHECK(without_carriage_returns(withPath->standardOutput) != "<unset>\n");
        CHECK(withPath->standardOutput.size() > 1);
    }

    TEST_CASE("process - an empty environment value removes the variable") {
        process_desc desc = child({"env", "PATH"});
        desc.environment = {{"PATH", ""}};
        const result<process_result> finished = process::run(desc);

        REQUIRE(finished.has_value());
        CHECK(without_carriage_returns(finished->standardOutput) == "<unset>\n");
    }

    TEST_CASE("process - environment names are case-insensitive on Windows") {
        if constexpr (CONJURE_PLATFORM_WINDOWS == 1) {
            process_desc desc = child({"env", "PATH"});
            desc.environment = {{"path", "overridden"}};
            const result<process_result> finished = process::run(desc);

            REQUIRE(finished.has_value());
            CHECK(without_carriage_returns(finished->standardOutput) == "overridden\n");
        }
    }

    TEST_CASE("process - the working directory is applied") {
        const testing::temp_directory directory("core_process_cwd");
        process_desc desc = child({"cwd"});
        desc.workingDirectory = directory.path();
        const result<process_result> finished = process::run(desc);

        REQUIRE(finished.has_value());
        std::string reported = without_carriage_returns(finished->standardOutput);
        REQUIRE_FALSE(reported.empty());
        reported.pop_back();   // the newline

        std::error_code ignored = {};
        CHECK(std::filesystem::equivalent(std::filesystem::path(reported), directory.path(), ignored));
    }

    TEST_CASE("process - a missing working directory is NOT_FOUND before anything starts") {
        const testing::temp_directory directory("core_process_bad_cwd");
        process_desc desc = child({"cwd"});
        desc.workingDirectory = directory.path() / "does_not_exist";
        const result<process_result> finished = process::run(desc);

        REQUIRE_FALSE(finished.has_value());
        CHECK(finished.get_error().generic_code() == error_code::NOT_FOUND);
        CHECK(finished.get_error().message().find("working directory") != std::string::npos);
    }

    TEST_CASE("regression - code sweep F193 process a working directory at Windows' limit works and one past it is "
      "UNSUPPORTED naming the limit") {
        // One folder of exactly the longest length and one a character longer. Linux and macOS have no such limit.
        const testing::temp_directory directory("core_process_deep_cwd");
        const std::filesystem::path base = testing::long_directory(directory, 160);
        REQUIRE(base.native().size() + 2 < MAX_WINDOWS_WORKING_DIRECTORY);
        const usize filler = MAX_WINDOWS_WORKING_DIRECTORY - base.native().size() - 1;
        const std::filesystem::path longest = base / std::string(filler, 'e');
        const std::filesystem::path tooLong = base / std::string(filler + 1, 'f');
        REQUIRE(longest.native().size() == MAX_WINDOWS_WORKING_DIRECTORY);
        REQUIRE(std::filesystem::create_directory(testing::extended_length_path(longest)));
        REQUIRE(std::filesystem::create_directory(testing::extended_length_path(tooLong)));

        CHECK(can_start_process_in(longest));
        CHECK(can_start_process_in(longest / ""));
        // No folder is the current one, in which this program runs.
        CHECK(can_start_process_in({}));
        process_desc desc = child({"cwd"});
        desc.workingDirectory = longest;
        const result<process_result> fits = process::run(desc);
        CONJURE_REQUIRE_OK(fits);
        CHECK(fits->exitCode == 0);
        CHECK(fits->standardOutput.find(std::string(filler, 'e')) != std::string::npos);

        desc.workingDirectory = tooLong;
        const result<process_result> refused = process::run(desc);
        if constexpr (CONJURE_PLATFORM_WINDOWS == 1) {
            CHECK_FALSE(can_start_process_in(tooLong));
            CONJURE_CHECK_ERROR(refused, error_code::UNSUPPORTED);
            REQUIRE_FALSE(refused.has_value());
            const std::string message = refused.get_error().message();
            CAPTURE(message);
            CHECK(message.find("longer than 258 characters") != std::string::npos);
            CHECK(message.find("has 259") != std::string::npos);
        } else {
            CHECK(can_start_process_in(tooLong));
            CONJURE_CHECK_OK(refused);
        }
    }

#if CONJURE_PLATFORM_WINDOWS
    TEST_CASE("process - F749 a bare tool in the current directory requires an explicit path on Windows") {
        const testing::temp_directory directory("core_process_bare");
        constexpr std::string_view TOOL = "conjure_cwd_only_tool";
        const auto copy = testing::replaying_copy(directory, child_path(), TOOL, "exit 0\n");
        CONJURE_REQUIRE_OK(copy);
        const scoped_current_path here(directory.path());

        process_desc desc = child({"exit", "0"});
        desc.executable = TOOL;
        const auto ran = process::run(desc);
        process_detached_desc detached = detached_child(desc.arguments);
        detached.executable = TOOL;
        detached_child_guard guard(directory.file("release"));
        const auto started = process::start_detached(detached);
        if (started.has_value()) {
            guard.adopt(started.value());
        }

        CHECK_FALSE(started.has_value());
        REQUIRE_FALSE(ran.has_value());
        CHECK(ran.get_error().generic_code() == error_code::NOT_FOUND);
        const std::string &message = ran.get_error().message();
        CHECK(message.find(TOOL) != std::string::npos);
        CHECK(message.find("parent") != std::string::npos);
        CHECK(message.find("PATH") != std::string::npos);
        REQUIRE_FALSE(started.has_value());
        CHECK(started.get_error().generic_code() == error_code::NOT_FOUND);
        CHECK(started.get_error().message() == message);

        desc.executable = "./" + copy->filename().generic_string();
        CONJURE_REQUIRE_OK(process::run(desc));
    }

    TEST_CASE("regression - F749 Windows accepts an explicit program path without its exe extension") {
        std::filesystem::path executable = child_path();
        REQUIRE(executable.is_absolute());
        executable.replace_extension();

        SUBCASE("run") {
            process_desc desc = child({"exit", "21"});
            desc.executable = utf8_of(executable);
            const auto finished = process::run(desc);
            CONJURE_REQUIRE_OK(finished);
            CHECK(finished->exitCode == 21);
        }
        SUBCASE("start_detached") {
            const testing::temp_directory directory("core_process_without_extension");
            const auto report = directory.file("report.txt");
            detached_child_guard guard(directory.file("release"));
            process_detached_desc desc = detached_child({"report", utf8_of(report), guard.release_argument()});
            desc.executable = utf8_of(executable);
            const auto started = process::start_detached(desc);
            CONJURE_REQUIRE_OK(started);
            guard.adopt(started.value());
            const auto fields = wait_for_report(report);
            REQUIRE(fields.contains("pid"));
            CHECK(fields.at("pid") == std::to_string(started.value()));
        }
    }

    TEST_CASE("process - F749 Windows searches beside the parent and in absolute inherited PATH entries") {
        const testing::temp_directory directory("core_process_search");
        const testing::temp_directory programs("core_process_programs");
        // A wrong search order picks a text file and fails to start the requested program.
        CONJURE_REQUIRE_OK(directory.write_text("conjure_path_tool.exe", "current directory decoy"));
        CONJURE_REQUIRE_OK(programs.write_text(child_path().filename().generic_string(), "PATH decoy"));
        const auto copy = testing::replaying_copy(programs, child_path(), "conjure_path_tool", "exit 21\n");
        CONJURE_REQUIRE_OK(copy);
        const scoped_current_path here(directory.path());

        // Restrict the inherited PATH for this case. A bare name must never pick up a relative entry.
        struct restore_path {
            std::wstring previous = {};
            ~restore_path() {
                SetEnvironmentVariableW(L"PATH", previous.empty() ? nullptr : previous.c_str());
            }
        };
        restore_path restore = {};
        const DWORD size = GetEnvironmentVariableW(L"PATH", nullptr, 0);
        if (size > 0) {
            restore.previous.resize(size);
            const DWORD read = GetEnvironmentVariableW(L"PATH", restore.previous.data(), size);
            REQUIRE(read < size);
            restore.previous.resize(read);
        }
        const std::wstring search = L";.;\"" + programs.path().wstring() + L"\"";
        REQUIRE(SetEnvironmentVariableW(L"PATH", search.c_str()) != FALSE);
        process_desc desc = child({"exit", "21"});
        desc.executable = "conjure_path_tool";
        desc.environment = {{"PATH", ""}};
        const auto fromPath = process::run(desc);
        CONJURE_REQUIRE_OK(fromPath);
        CHECK(fromPath->exitCode == 21);

        desc.executable = child_path().stem().generic_string();
        const auto sibling = process::run(desc);
        CONJURE_REQUIRE_OK(sibling);
        CHECK(sibling->exitCode == 21);
    }
#endif

    TEST_CASE("process - a missing executable is NOT_FOUND with the operating system's message") {
        const testing::temp_directory directory("core_process_missing");
        process_desc desc = {};
        desc.executable = (directory.path() / "does_not_exist").generic_string();
        const result<process_result> finished = process::run(desc);

        REQUIRE_FALSE(finished.has_value());
        CHECK(finished.get_error().generic_code() == error_code::NOT_FOUND);
        const std::string &message = finished.get_error().message();
        CHECK(message.find("does_not_exist") != std::string::npos);
        CHECK(message.size() > desc.executable.size() + 10);   // carries the OS text, not just the path
    }

    TEST_CASE("process - inconsistent descriptions are INVALID_ARGUMENT") {
        process_desc empty = {};
        const result<process_result> noExecutable = process::run(empty);
        REQUIRE_FALSE(noExecutable.has_value());
        CHECK(noExecutable.get_error().generic_code() == error_code::INVALID_ARGUMENT);

        process_desc negative = child({"exit", "0"});
        negative.timeoutSeconds = -1.0;
        const result<process_result> badTimeout = process::run(negative);
        REQUIRE_FALSE(badTimeout.has_value());
        CHECK(badTimeout.get_error().generic_code() == error_code::INVALID_ARGUMENT);

        process_desc merged = child({"exit", "0"});
        merged.captureStdout = false;
        merged.mergeStderr = true;
        const result<process_result> badMerge = process::run(merged);
        REQUIRE_FALSE(badMerge.has_value());
        CHECK(badMerge.get_error().generic_code() == error_code::INVALID_ARGUMENT);

        const result<process> notStarted = process::start(empty);
        CHECK_FALSE(notStarted.has_value());
    }

    TEST_CASE("process - an embedded NUL in the executable, an argument or the environment is INVALID_ARGUMENT") {
        // The operating system takes NUL-terminated strings, so each of these would otherwise be cut short
        // silently: a different program, a truncated argument, a shortened variable.
        const std::string withNul("a\0b", 3);

        process_desc badExecutable = child({"exit", "0"});
        badExecutable.executable = child_path().generic_string() + withNul;
        process_desc badArgument = child({"echo", withNul});
        process_desc badName = child({"exit", "0"});
        badName.environment = {{"CONJURE_FINE", "1"}, {withNul, "1"}};
        process_desc badValue = child({"exit", "0"});
        badValue.environment = {{"CONJURE_NUL_VALUE", withNul}};

        const std::vector<std::pair<process_desc, std::string>> cases = {
            {badExecutable, "executable"},
            {badArgument, "arguments[1]"},
            {badName, "environment entry 1"},
            {badValue, "environment entry 0"},
        };
        for (const std::pair<process_desc, std::string> &entry : cases) {
            const std::string &field = entry.second;
            CAPTURE(field);
            const result<process_result> finished = process::run(entry.first);
            REQUIRE_FALSE(finished.has_value());
            CHECK(finished.get_error().generic_code() == error_code::INVALID_ARGUMENT);
            CHECK(finished.get_error().message().find(field) != std::string::npos);
            CHECK(finished.get_error().message().find("NUL") != std::string::npos);
        }
    }

    TEST_CASE("process - batch files are refused on Windows because cmd.exe would re-parse the arguments") {
        if constexpr (CONJURE_PLATFORM_WINDOWS == 1) {
            const testing::temp_directory directory("core_process_batch");
            const std::filesystem::path lower = directory.write_file("tool.cmd", "@echo off\r\necho %1\r\n");
            const std::filesystem::path upper = directory.write_file("TOOL.BAT", "@echo off\r\necho %1\r\n");

            // Win32 drops trailing dots and spaces, so these spellings still run cmd.exe.
            const std::vector<std::string> executables = {
                utf8_of(lower),
                utf8_of(upper),
                utf8_of(lower) + ".",
                utf8_of(upper) + ". ",
            };
            for (const std::string &executable : executables) {
                CAPTURE(executable);
                process_desc desc = {};
                desc.executable = executable;
                desc.arguments = {"safe&echo injected"};
                const result<process> started = process::start(desc);
                REQUIRE_FALSE(started.has_value());
                CHECK(started.get_error().generic_code() == error_code::INVALID_ARGUMENT);
                CHECK(started.get_error().message().find("cmd.exe") != std::string::npos);
            }
        }
    }

    TEST_CASE("process - the timeout kills a child that runs too long") {
        process_desc desc = child({"sleep", "10000"});
        desc.timeoutSeconds = 0.5;
        const steady_clock::time_point begin = steady_clock::now();
        const result<process_result> finished = process::run(desc);
        const f64 elapsed = seconds_since(begin);

        REQUIRE(finished.has_value());
        CHECK(finished->timedOut);
        CHECK(finished->exitCode == process::KILLED_EXIT_CODE);
        CHECK(finished->elapsedSeconds >= 0.4);
        CHECK(elapsed < 8.0);
    }

    TEST_CASE("process - a child that finishes within the timeout is not reported as timed out") {
        process_desc desc = child({"echo", "quick"});
        desc.timeoutSeconds = 30.0;
        const result<process_result> finished = process::run(desc);

        REQUIRE(finished.has_value());
        CHECK_FALSE(finished->timedOut);
        CHECK(finished->exitCode == 0);
        CHECK(without_carriage_returns(finished->standardOutput) == "quick\n");
    }

    TEST_CASE("process - large output on both streams is drained without deadlock") {
        constexpr usize BYTES_PER_STREAM = 1u << 20;
        const result<process_result> finished = process::run(child({"flood", std::to_string(BYTES_PER_STREAM)}));

        REQUIRE(finished.has_value());
        CHECK(finished->exitCode == 0);
        CHECK(finished->standardOutput.size() == BYTES_PER_STREAM);
        CHECK(finished->standardError.size() == BYTES_PER_STREAM);
        CHECK(all_x(finished->standardOutput));
        CHECK(all_x(finished->standardError));
    }

    TEST_CASE("process - large merged output keeps every byte") {
        constexpr usize BYTES_PER_STREAM = 1u << 18;
        process_desc desc = child({"flood", std::to_string(BYTES_PER_STREAM)});
        desc.mergeStderr = true;
        const result<process_result> finished = process::run(desc);

        REQUIRE(finished.has_value());
        CHECK(finished->standardOutput.size() == 2 * BYTES_PER_STREAM);
        CHECK(finished->standardError.empty());
        CHECK(all_x(finished->standardOutput));
    }

    TEST_CASE("process - uncaptured streams leave the result empty and need no pipes") {
        process_desc desc = child({"exit", "7"});
        desc.captureStdout = false;
        desc.captureStderr = false;
        const result<process_result> finished = process::run(desc);

        REQUIRE(finished.has_value());
        CHECK(finished->exitCode == 7);
        CHECK(finished->standardOutput.empty());
        CHECK(finished->standardError.empty());
    }

    TEST_CASE("process - standard input is the null device so children never wait for the parent") {
        const result<process_result> finished = process::run(child({"stdin"}));

        REQUIRE(finished.has_value());
        CHECK(finished->exitCode == 0);
        CHECK(without_carriage_returns(finished->standardOutput) == "0\n");
    }

    TEST_CASE("process - start, is_running and wait follow the child's lifetime") {
        result<process> started = process::start(child({"sleep", "300"}));
        REQUIRE(started.has_value());
        process &running = started.value();

        CHECK(running.is_running());
        CHECK(running.process_id() != 0);

        const result<process_result> finished = running.wait();
        REQUIRE(finished.has_value());
        CHECK(finished->exitCode == 0);
        CHECK_FALSE(finished->timedOut);
        CHECK(finished->elapsedSeconds >= 0.25);
        CHECK_FALSE(running.is_running());
        CHECK(running.process_id() != 0);
    }

    TEST_CASE("process - kill stops a running child and wait reports KILLED_EXIT_CODE") {
        result<process> started = process::start(child({"sleep", "10000"}));
        REQUIRE(started.has_value());
        process &running = started.value();
        REQUIRE(running.is_running());

        const steady_clock::time_point begin = steady_clock::now();
        running.kill();
        const result<process_result> finished = running.wait();

        REQUIRE(finished.has_value());
        CHECK(finished->exitCode == process::KILLED_EXIT_CODE);
        CHECK_FALSE(finished->timedOut);
        CHECK(seconds_since(begin) < 5.0);
        CHECK_FALSE(running.is_running());

        // Killing again, or after the child is gone, is harmless.
        running.kill();
    }

    TEST_CASE("process - kill from another thread unblocks wait") {
        result<process> started = process::start(child({"sleep", "10000"}));
        REQUIRE(started.has_value());
        process &running = started.value();

        std::thread killer([&running] {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            running.kill();
        });
        const steady_clock::time_point begin = steady_clock::now();
        const result<process_result> finished = running.wait();
        killer.join();

        REQUIRE(finished.has_value());
        CHECK(finished->exitCode == process::KILLED_EXIT_CODE);
        CHECK_FALSE(finished->timedOut);
        CHECK(seconds_since(begin) < 5.0);
    }

    TEST_CASE("process - a stop request ends run") {
        std::stop_source stop = {};
        SUBCASE("made before the child starts") {
            stop.request_stop();
        }
        SUBCASE("made while it runs") {}
        std::jthread stopper([&stop] {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            stop.request_stop();
        });
        const steady_clock::time_point begin = steady_clock::now();
        const result<process_result> finished = process::run(child({"sleep", "10000"}), stop.get_token());
        REQUIRE(finished.has_value());
        CHECK(finished->exitCode == process::KILLED_EXIT_CODE);
        CHECK_FALSE(finished->timedOut);
        CHECK(seconds_since(begin) < 5.0);
    }

    TEST_CASE("process - is_running polled from another thread while wait blocks keeps the exit code") {
        // The child runs until a marker file appears, and the marker is created only once the poller has
        // seen the child alive, so the check does not depend on how quickly a loaded runner schedules
        // either side.
        const testing::temp_directory directory("core_process_poll");
        const std::filesystem::path marker = directory.path() / "release";
        result<process> started = process::start(child({"wait-for", utf8_of(marker)}));
        REQUIRE(started.has_value());
        process &running = started.value();

        std::atomic<bool> stop = false;
        std::atomic<int> polls = 0;
        std::thread poller([&running, &stop, &polls] {
            while (!stop.load()) {
                if (running.is_running()) {
                    polls.fetch_add(1);
                }
                std::this_thread::sleep_for(std::chrono::microseconds(100));
            }
        });
        std::thread releaser([&polls, &marker] {
            const steady_clock::time_point begin = steady_clock::now();
            while (polls.load() == 0 && seconds_since(begin) < 30.0) {
                std::this_thread::yield();
            }
            std::ofstream release(marker);
        });

        process_desc exitDesc = child({"exit", "9"});
        const result<process_result> finished = running.wait();
        stop.store(true);
        poller.join();
        releaser.join();

        REQUIRE(finished.has_value());
        CHECK(finished->exitCode == 0);
        CHECK(polls.load() > 0);   // the poller saw the child alive at least once
        CHECK_FALSE(running.is_running());

        // The same with a non-zero code, so a lost status (KILLED_EXIT_CODE) or a made-up 0 would be caught.
        result<process> nonZero = process::start(exitDesc);
        REQUIRE(nonZero.has_value());
        std::atomic<bool> stopSecond = false;
        std::thread secondPoller([&nonZero, &stopSecond] {
            while (!stopSecond.load()) {
                CONJURE_UNUSED(nonZero->is_running());
            }
        });
        const result<process_result> nonZeroResult = nonZero->wait();
        stopSecond.store(true);
        secondPoller.join();
        REQUIRE(nonZeroResult.has_value());
        CHECK(nonZeroResult->exitCode == 9);
    }

    TEST_CASE("process - the child is placed into a job object on Windows") {
        if constexpr (CONJURE_PLATFORM_WINDOWS == 1) {
            // Job assignment failing is logged as a warning; a clean run proves kill() reaches
            // the whole tree.
            testing::log_capture capture = {};
            const result<process_result> finished = process::run(child({"exit", "0"}));
            REQUIRE(finished.has_value());
            CHECK_FALSE(capture.contains("no job object"));
            CHECK(capture.count(log_level::WARN) == 0);
        }
    }

    TEST_CASE("process - wait enforces the timeout of a started process") {
        process_desc desc = child({"sleep", "10000"});
        desc.timeoutSeconds = 0.3;
        result<process> started = process::start(desc);
        REQUIRE(started.has_value());

        const result<process_result> finished = started->wait();
        REQUIRE(finished.has_value());
        CHECK(finished->timedOut);
        CHECK(finished->exitCode == process::KILLED_EXIT_CODE);
    }

    TEST_CASE("process - read_output drains incrementally and wait returns the remainder") {
        result<process> started = process::start(child({"trickle", "5", "20"}));
        REQUIRE(started.has_value());
        process &running = started.value();

        std::string collected = {};
        while (running.is_running()) {
            running.read_output(collected);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        const result<process_result> finished = running.wait();
        REQUIRE(finished.has_value());

        const std::string all = without_carriage_returns(collected + finished->standardOutput);
        CHECK(all == "line0\nline1\nline2\nline3\nline4\n");
        CHECK(finished->exitCode == 0);

        // Everything was handed out exactly once; nothing is left to read.
        std::string leftovers = {};
        CHECK(running.read_output(leftovers) == 0);
        CHECK(running.read_error(leftovers) == 0);
        CHECK(leftovers.empty());
    }

    TEST_CASE("process - read_output and read_error are safe from another thread while the child floods") {
        constexpr usize BYTES_PER_STREAM = 1u << 18;
        result<process> started = process::start(child({"flood", std::to_string(BYTES_PER_STREAM)}));
        REQUIRE(started.has_value());
        process &running = started.value();

        std::string outputFromThread = {};
        std::string errorFromThread = {};
        std::atomic<bool> stop = false;
        std::thread reader([&running, &outputFromThread, &errorFromThread, &stop] {
            while (!stop.load()) {
                running.read_output(outputFromThread);
                running.read_error(errorFromThread);
                std::this_thread::sleep_for(std::chrono::microseconds(200));
            }
        });

        const result<process_result> finished = running.wait();
        stop.store(true);
        reader.join();

        REQUIRE(finished.has_value());
        CHECK(outputFromThread.size() + finished->standardOutput.size() == BYTES_PER_STREAM);
        CHECK(errorFromThread.size() + finished->standardError.size() == BYTES_PER_STREAM);
        CHECK(all_x(outputFromThread));
        CHECK(all_x(errorFromThread));
        CHECK(all_x(finished->standardOutput));
        CHECK(all_x(finished->standardError));
    }

    TEST_CASE("process - wait fails with INVALID_STATE when not started or already waited") {
        process inert = {};
        const result<process_result> neverStarted = inert.wait();
        REQUIRE_FALSE(neverStarted.has_value());
        CHECK(neverStarted.get_error().generic_code() == error_code::INVALID_STATE);

        result<process> started = process::start(child({"exit", "3"}));
        REQUIRE(started.has_value());
        const result<process_result> first = started->wait();
        REQUIRE(first.has_value());
        CHECK(first->exitCode == 3);

        const result<process_result> second = started->wait();
        REQUIRE_FALSE(second.has_value());
        CHECK(second.get_error().generic_code() == error_code::INVALID_STATE);
    }

    TEST_CASE("process - a default-constructed process is inert") {
        process inert = {};
        CHECK_FALSE(inert.is_running());
        CHECK(inert.process_id() == 0);
        inert.kill();

        std::string output = {};
        CHECK(inert.read_output(output) == 0);
        CHECK(inert.read_error(output) == 0);
        CHECK(output.empty());
    }

    TEST_CASE("process - destroying a running process kills it promptly") {
        const steady_clock::time_point begin = steady_clock::now();
        {
            result<process> started = process::start(child({"sleep", "10000"}));
            REQUIRE(started.has_value());
            CHECK(started->is_running());
        }
        CHECK(seconds_since(begin) < 5.0);
    }

    TEST_CASE("process - a process can be moved while running") {
        result<process> started = process::start(child({"sleep", "300"}));
        REQUIRE(started.has_value());

        process moved(std::move(started.value()));
        CHECK_FALSE(started->is_running());
        CHECK(started->process_id() == 0);
        CHECK(moved.is_running());

        process assigned = {};
        assigned = std::move(moved);
        CHECK_FALSE(moved.is_running());
        CHECK(assigned.is_running());

        const result<process_result> finished = assigned.wait();
        REQUIRE(finished.has_value());
        CHECK(finished->exitCode == 0);
    }

    TEST_CASE("process - move assignment over a running process kills the old child") {
        result<process> longRunning = process::start(child({"sleep", "10000"}));
        REQUIRE(longRunning.has_value());
        result<process> quick = process::start(child({"exit", "5"}));
        REQUIRE(quick.has_value());

        const steady_clock::time_point begin = steady_clock::now();
        longRunning.value() = std::move(quick.value());
        CHECK(seconds_since(begin) < 5.0);

        const result<process_result> finished = longRunning->wait();
        REQUIRE(finished.has_value());
        CHECK(finished->exitCode == 5);
    }

    TEST_CASE("process - elapsedSeconds measures the run") {
        const result<process_result> finished = process::run(child({"sleep", "200"}));

        REQUIRE(finished.has_value());
        CHECK(finished->elapsedSeconds >= 0.15);
        CHECK(finished->elapsedSeconds < 30.0);
    }

    TEST_CASE("process - children started concurrently from two threads do not inherit each other's pipes") {
        // A pipe end leaks only while another start() is in flight: the slow child must not
        // receive the fast child's write end, or the fast child's reader never sees end-of-file
        // until the slow child dies. Both threads release the barrier and start at the same moment.
        // The slow child waits for a marker that is never created, so it outlives the fast one
        // however long the runner stalls; a watchdog kills it after 30 s so a leak fails the case
        // instead of hanging it.
        const testing::temp_directory directory("core_process_pipes");
        const std::string neverCreated = utf8_of(directory.path() / "never");
        std::barrier<> ready(2);
        std::optional<result<process>> slow = std::nullopt;
        std::optional<result<process>> fast = std::nullopt;

        std::thread slowStarter([&slow, &ready, &neverCreated] {
            ready.arrive_and_wait();
            slow.emplace(process::start(child({"wait-for", neverCreated})));
        });
        std::thread fastStarter([&fast, &ready] {
            ready.arrive_and_wait();
            fast.emplace(process::start(child({"echo", "fast"})));
        });
        slowStarter.join();
        fastStarter.join();

        REQUIRE(slow.has_value());
        REQUIRE(fast.has_value());
        REQUIRE(slow->has_value());
        REQUIRE(fast->has_value());

        process &slowProcess = slow->value();
        std::atomic<bool> done = false;
        std::atomic<bool> watchdogFired = false;
        std::thread watchdog([&slowProcess, &done, &watchdogFired] {
            const steady_clock::time_point begin = steady_clock::now();
            while (!done.load()) {
                if (seconds_since(begin) > 30.0) {
                    watchdogFired.store(true);
                    slowProcess.kill();
                    return;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        });

        const result<process_result> fastResult = fast->value().wait();
        const bool slowStillRunning = slowProcess.is_running();
        done.store(true);
        watchdog.join();

        REQUIRE(fastResult.has_value());
        CHECK(without_carriage_returns(fastResult->standardOutput) == "fast\n");
        CHECK_FALSE(watchdogFired.load());
        CHECK(slowStillRunning);

        slowProcess.kill();
        const result<process_result> slowResult = slowProcess.wait();
        REQUIRE(slowResult.has_value());
        CHECK(slowResult->exitCode == process::KILLED_EXIT_CODE);
    }

    TEST_CASE("process - children inherit no descriptor beyond the standard streams") {
        if constexpr (!CHILDREN_INHERIT_ONLY_STANDARD_STREAMS) {
            MESSAGE("glibc before 2.34 cannot close inherited descriptors in a spawned child");
            return;
        }

        // A descriptor without close-on-exec: libstdc++ opens file streams through fopen, which leaves
        // O_CLOEXEC off, so before the closefrom file action every Linux child inherited it. Windows limits
        // inheritance to the standard handles and the child reports 0 there by construction.
        const testing::temp_directory directory("core_process_fds");
        std::ofstream held(directory.path() / "held.txt");
        REQUIRE(held.is_open());

        const result<process_result> finished = process::run(child({"fds"}));
        held.close();

        REQUIRE(finished.has_value());
        CHECK(finished->exitCode == 0);
        CHECK(without_carriage_returns(finished->standardOutput) == "0\n");
    }

    TEST_CASE("process - start_detached returns the id of the child it started") {
        const testing::temp_directory directory("core_process_detached_pid");
        const std::filesystem::path reportFile = directory.path() / "report.txt";
        detached_child_guard guard(directory.path() / "release");

        const result<u32> started =
          process::start_detached(detached_child({"report", utf8_of(reportFile), guard.release_argument()}));
        REQUIRE(started.has_value());
        guard.adopt(started.value());

        const std::map<std::string, std::string> fields = wait_for_report(reportFile);
        REQUIRE(fields.contains("pid"));
        CHECK(started.value() != 0);
        CHECK(fields.at("pid") == std::to_string(started.value()));
    }

    TEST_CASE("process - start_detached applies the working directory") {
        // The report file is named relative to the child's current directory, so it lands in the working
        // directory and not in the test's.
        const testing::temp_directory directory("core_process_detached_cwd");
        const std::filesystem::path work = directory.path() / "work";
        std::error_code created = {};
        REQUIRE(std::filesystem::create_directory(work, created));
        detached_child_guard guard(directory.path() / "release");

        process_detached_desc desc = detached_child({"report", "detached_cwd_report.txt", guard.release_argument()});
        desc.workingDirectory = work;
        const result<u32> started = process::start_detached(desc);
        REQUIRE(started.has_value());
        guard.adopt(started.value());

        const std::map<std::string, std::string> fields = wait_for_report(work / "detached_cwd_report.txt");
        REQUIRE(fields.contains("cwd"));
        std::error_code ignored = {};
        CHECK(std::filesystem::equivalent(std::filesystem::path(fields.at("cwd")), work, ignored));
        CHECK_FALSE(std::filesystem::exists(std::filesystem::current_path(ignored) / "detached_cwd_report.txt"));
    }

    TEST_CASE("process - start_detached passes environment overrides to the child") {
        const testing::temp_directory directory("core_process_detached_env");
        const std::filesystem::path reportFile = directory.path() / "report.txt";
        detached_child_guard guard(directory.path() / "release");

        process_detached_desc desc =
          detached_child({"report", utf8_of(reportFile), guard.release_argument(), "CONJURE_DETACHED_VARIABLE"});
        desc.environment = {{"CONJURE_DETACHED_VARIABLE", "hello from parent"}};
        const result<u32> started = process::start_detached(desc);
        REQUIRE(started.has_value());
        guard.adopt(started.value());

        const std::map<std::string, std::string> fields = wait_for_report(reportFile);
        REQUIRE(fields.contains("env"));
        CHECK(fields.at("env") == "hello from parent");
    }

    TEST_CASE("process - start_detached removes a variable given an empty value, as run() does") {
        const testing::temp_directory directory("core_process_detached_env_removed");
        const std::filesystem::path reportFile = directory.path() / "report.txt";
        detached_child_guard guard(directory.path() / "release");

        process_detached_desc desc = detached_child({"report", utf8_of(reportFile), guard.release_argument(), "PATH"});
        desc.environment = {{"PATH", ""}};
        const result<u32> started = process::start_detached(desc);
        REQUIRE(started.has_value());
        guard.adopt(started.value());

        const std::map<std::string, std::string> fields = wait_for_report(reportFile);
        REQUIRE(fields.contains("env"));
        CHECK(fields.at("env") == "UNSET");
    }

    TEST_CASE("process - start_detached reports a missing executable as run() does") {
        const testing::temp_directory directory("core_process_detached_missing");
        const std::string executable = (directory.path() / "does_not_exist").generic_string();
        process_desc runDesc = {};
        runDesc.executable = executable;
        process_detached_desc detachedDesc = {};
        detachedDesc.executable = executable;

        const result<process_result> ran = process::run(runDesc);
        const result<u32> started = process::start_detached(detachedDesc);

        REQUIRE_FALSE(ran.has_value());
        REQUIRE_FALSE(started.has_value());
        CHECK(started.get_error().generic_code() == error_code::NOT_FOUND);
        CHECK(started.get_error().generic_code() == ran.get_error().generic_code());
        CHECK(started.get_error().message() == ran.get_error().message());
    }

    TEST_CASE("process - start_detached reports a missing working directory as run() does") {
        const testing::temp_directory directory("core_process_detached_bad_cwd");
        process_desc runDesc = child({"cwd"});
        runDesc.workingDirectory = directory.path() / "does_not_exist";
        process_detached_desc detachedDesc = detached_child({"cwd"});
        detachedDesc.workingDirectory = runDesc.workingDirectory;

        const result<process_result> ran = process::run(runDesc);
        const result<u32> started = process::start_detached(detachedDesc);

        REQUIRE_FALSE(ran.has_value());
        REQUIRE_FALSE(started.has_value());
        CHECK(started.get_error().generic_code() == ran.get_error().generic_code());
        CHECK(started.get_error().message() == ran.get_error().message());
    }

    TEST_CASE("process - start_detached refuses an argument with an embedded NUL and starts nothing") {
        const testing::temp_directory directory("core_process_detached_nul");
        const std::filesystem::path reportFile = directory.path() / "report.txt";
        const std::string withNul("a\0b", 3);

        const result<u32> started = process::start_detached(
          detached_child({"report", utf8_of(reportFile), utf8_of(directory.path() / "release"), withNul})
        );

        REQUIRE_FALSE(started.has_value());
        CHECK(started.get_error().generic_code() == error_code::INVALID_ARGUMENT);
        CHECK(started.get_error().message().find("arguments[3]") != std::string::npos);
        // Refused before anything was launched, so there is no child that could still write the file.
        CHECK_FALSE(std::filesystem::exists(reportFile));
    }

    TEST_CASE("process - start_detached refuses batch files on Windows because cmd.exe would re-parse the arguments") {
        if constexpr (CONJURE_PLATFORM_WINDOWS == 1) {
            const testing::temp_directory directory("core_process_detached_batch");
            const std::filesystem::path script = directory.write_file("tool.cmd", "@echo off\r\necho %1\r\n");

            process_detached_desc desc = {};
            desc.executable = utf8_of(script);
            desc.arguments = {"safe&echo injected"};
            const result<u32> started = process::start_detached(desc);

            REQUIRE_FALSE(started.has_value());
            CHECK(started.get_error().generic_code() == error_code::INVALID_ARGUMENT);
            CHECK(started.get_error().message().find("cmd.exe") != std::string::npos);
        }
    }

    TEST_CASE("process - a console program started detached on Windows has no console window") {
        if constexpr (CONJURE_PLATFORM_WINDOWS == 1) {
            // conjure_process_child is a console program; started detached it must not open a console window.
            const testing::temp_directory directory("core_process_detached_console");
            const std::filesystem::path reportFile = directory.path() / "report.txt";
            detached_child_guard guard(directory.path() / "release");

            const result<u32> started =
              process::start_detached(detached_child({"report", utf8_of(reportFile), guard.release_argument()}));
            REQUIRE(started.has_value());
            guard.adopt(started.value());

            const std::map<std::string, std::string> fields = wait_for_report(reportFile);
            REQUIRE(fields.contains("console"));
            CHECK(fields.at("console") == "0");
        }
    }

#if !CONJURE_PLATFORM_WINDOWS
    TEST_CASE("process - a child whose exit status is lost to an ignored SIGCHLD reports KILLED_EXIT_CODE") {
        // With SIGCHLD ignored the kernel reaps children itself and waitpid fails with ECHILD: the status is
        // gone, and it used to be reported as exit code 0, a success the child never claimed.
        testing::log_capture logs = {};
        const auto previous = std::signal(SIGCHLD, SIG_IGN);
        const result<process_result> finished = process::run(child({"exit", "3"}));
        std::signal(SIGCHLD, previous);

        REQUIRE(finished.has_value());
        CHECK(finished->exitCode == process::KILLED_EXIT_CODE);
        CHECK(logs.contains(log_level::WARN, "exit status was lost"));
    }

    TEST_CASE("process - start_detached reaps a detached child that exited before the next call") {
        // waitid with WNOWAIT blocks until the first child has exited without reaping it, so it is a zombie
        // when the second call runs; that call reaps it, and the test's own waitpid then finds no such child.
        const result<u32> first = process::start_detached(detached_child({"exit", "0"}));
        REQUIRE(first.has_value());
        siginfo_t information = {};
        REQUIRE(::waitid(P_PID, static_cast<id_t>(first.value()), &information, WEXITED | WNOWAIT) == 0);

        const testing::temp_directory directory("core_process_detached_reap");
        const std::filesystem::path reportFile = directory.path() / "report.txt";
        detached_child_guard guard(directory.path() / "release");
        const result<u32> second =
          process::start_detached(detached_child({"report", utf8_of(reportFile), guard.release_argument()}));
        REQUIRE(second.has_value());
        guard.adopt(second.value());

        // errno is read before any CHECK: doctest's own reporting may change it.
        errno = 0;
        const pid_t reaped = ::waitpid(static_cast<pid_t>(first.value()), nullptr, WNOHANG);
        const int reapError = errno;
        CHECK(reaped == -1);
        CHECK(reapError == ECHILD);
    }
#endif

    TEST_CASE("process - a zero-length write by the child does not end the capture early") {
        const result<process_result> finished = process::run(child({"zero-write"}));

        REQUIRE(finished.has_value());
        CHECK(finished->exitCode == 0);
        CHECK(without_carriage_returns(finished->standardOutput) == "before\nafter\n");
    }

    TEST_CASE("process - standard error alone can be captured while standard output is inherited") {
        process_desc desc = child({"stderr", "only", "this"});
        desc.captureStdout = false;
        desc.captureStderr = true;
        const result<process_result> finished = process::run(desc);

        REQUIRE(finished.has_value());
        CHECK(finished->exitCode == 0);
        CHECK(finished->standardOutput.empty());
        CHECK(without_carriage_returns(finished->standardError) == "only this\n");
    }

    TEST_CASE("process - environment names must be non-empty and free of '='") {
        process_desc emptyName = child({"exit", "0"});
        emptyName.environment = {{"", "value"}};
        const result<process_result> noName = process::run(emptyName);
        REQUIRE_FALSE(noName.has_value());
        CHECK(noName.get_error().generic_code() == error_code::INVALID_ARGUMENT);

        process_desc equalsInName = child({"exit", "0"});
        equalsInName.environment = {{"NAME=1", "value"}};
        const result<process_result> badName = process::run(equalsInName);
        REQUIRE_FALSE(badName.has_value());
        CHECK(badName.get_error().generic_code() == error_code::INVALID_ARGUMENT);
        CHECK(badName.get_error().message().find("NAME=1") != std::string::npos);
    }

    TEST_CASE("process - removing every inherited variable leaves the child an empty environment") {
        const result<process_result> listed = process::run(child({"envlist"}));
        REQUIRE(listed.has_value());
        REQUIRE(listed->exitCode == 0);

        process_desc desc = child({"env", "PATH"});
        std::string name = {};
        for (const char character : without_carriage_returns(listed->standardOutput)) {
            if (character == '\n') {
                if (!name.empty()) {
                    desc.environment.emplace_back(name, "");
                }
                name.clear();
                continue;
            }
            name.push_back(character);
        }
        REQUIRE_FALSE(desc.environment.empty());

        const result<process_result> finished = process::run(desc);
        REQUIRE(finished.has_value());
        CHECK(finished->exitCode == 0);
        CHECK(without_carriage_returns(finished->standardOutput) == "<unset>\n");
    }

    TEST_CASE("process - non-finite timeouts are rejected and huge ones are honoured") {
        process_desc notANumber = child({"exit", "0"});
        notANumber.timeoutSeconds = std::numeric_limits<f64>::quiet_NaN();
        const result<process_result> nan = process::run(notANumber);
        REQUIRE_FALSE(nan.has_value());
        CHECK(nan.get_error().generic_code() == error_code::INVALID_ARGUMENT);

        process_desc infinite = child({"exit", "0"});
        infinite.timeoutSeconds = std::numeric_limits<f64>::infinity();
        const result<process_result> inf = process::run(infinite);
        REQUIRE_FALSE(inf.has_value());
        CHECK(inf.get_error().generic_code() == error_code::INVALID_ARGUMENT);

        process_desc huge = child({"echo", "patient"});
        huge.timeoutSeconds = 1.0e300;
        const result<process_result> finished = process::run(huge);
        REQUIRE(finished.has_value());
        CHECK_FALSE(finished->timedOut);
        CHECK(finished->exitCode == 0);
        CHECK(without_carriage_returns(finished->standardOutput) == "patient\n");

        process_desc maximum = child({"echo", "max"});
        maximum.timeoutSeconds = std::numeric_limits<f64>::max();
        const result<process_result> atMax = process::run(maximum);
        REQUIRE(atMax.has_value());
        CHECK_FALSE(atMax->timedOut);
    }

    TEST_CASE("process - a relative executable path is resolved against the parent's directory") {
        // The header promises resolution against the parent's current directory, not against
        // workingDirectory, so the helper is addressed relative to its own directory while the
        // child runs somewhere else.
        const testing::temp_directory directory("core_process_relative");
        const scoped_current_path inChildDirectory(child_path().parent_path());

        process_desc desc = {};
        desc.executable = "./" + child_path().filename().generic_string();
        desc.arguments = {"cwd"};
        desc.workingDirectory = directory.path();
        const result<process_result> finished = process::run(desc);

        REQUIRE(finished.has_value());
        CHECK(finished->exitCode == 0);
        std::string reported = without_carriage_returns(finished->standardOutput);
        REQUIRE_FALSE(reported.empty());
        reported.pop_back();   // the newline

        std::error_code ignored = {};
        CHECK(std::filesystem::equivalent(std::filesystem::path(reported), directory.path(), ignored));
    }

    TEST_CASE("process - process_id is the child's own identifier") {
        result<process> started = process::start(child({"pid"}));
        REQUIRE(started.has_value());
        const u32 reportedByParent = started->process_id();
        CHECK(reportedByParent != 0);

        const result<process_result> finished = started->wait();
        REQUIRE(finished.has_value());
        CHECK(finished->exitCode == 0);

        const std::string printed = without_carriage_returns(finished->standardOutput);
        REQUIRE_FALSE(printed.empty());
        CHECK(std::stoull(printed) == reportedByParent);
    }

    TEST_CASE("process - the open file allowance reflects the effective limit") {
        const u64 reported = open_file_limit();
#if CONJURE_PLATFORM_WINDOWS
        CHECK(reported == std::numeric_limits<u64>::max());
#else
        rlimit current = {};
        REQUIRE(::getrlimit(RLIMIT_NOFILE, &current) == 0);
        CHECK(reported == static_cast<u64>(current.rlim_cur));
#endif
        CHECK(open_file_limit() == reported);
    }

    TEST_CASE("process - current_process_id is the calling process's operating system id") {
        const u32 reported = current_process_id();
        CHECK(reported != 0);
        CHECK(reported == operating_system_process_id());
    }

    TEST_CASE("process - is_process_running knows a process that runs from one that ended and one that never was") {
        CHECK(is_process_running(current_process_id()));
        CHECK_FALSE(is_process_running(0));
        CHECK_FALSE(is_process_running(2'147'483'647));     // no system gives such a number
        CHECK_FALSE(is_process_running(4'294'967'295));
        // The first process of the system, which belongs to somebody else.
        CHECK(is_process_running(CONJURE_PLATFORM_WINDOWS == 1 ? 4U : 1U));

        result<process> started = process::start(child({"sleep", "10000"}));
        REQUIRE(started.has_value());
        const u32 id = started->process_id();
        CHECK(is_process_running(id));
#if CONJURE_PLATFORM_WINDOWS
        CHECK_FALSE(is_process_running(id + 1));        // Windows itself takes it for the same process
#endif
        started->kill();
        REQUIRE(started->wait().has_value());
        CHECK_FALSE(is_process_running(id));
    }

    TEST_CASE("process - computer_name is the calling computer's name, the same each time") {
        const std::string name = computer_name();
        CHECK_FALSE(name.empty());
        CHECK(name.find('\0') == std::string::npos);
        CHECK(computer_name() == name);
    }

    TEST_CASE("process - children start with default signal dispositions") {
        // SIGINT is ignored for the duration of the spawn; the child must not inherit that.
        const auto previous = std::signal(SIGINT, SIG_IGN);
        const result<process_result> finished = process::run(child({"signals"}));
        std::signal(SIGINT, previous);

        REQUIRE(finished.has_value());
        CHECK(finished->exitCode == 0);
        CHECK(without_carriage_returns(finished->standardOutput) == "default\n");
    }

#if CONJURE_PLATFORM_WINDOWS
    // The helper holds both writers outside its child's job. Our separate timeout bounds even a
    // regression in which that helper joins blocked readers forever.
    TEST_CASE("regression - code sweep F235 a timeout returns with pipe writers outside the job") {
        process_desc desc = child({"hold-writers", "wait"});
        desc.timeoutSeconds = 10.0;
        const auto finished = process::run(desc);
        CONJURE_REQUIRE_OK(finished);
        CHECK_FALSE(finished->timedOut);
        CHECK(finished->exitCode == 0);
        CHECK(finished->standardOutput == "out");
        CHECK(finished->standardError == "err");
    }

    TEST_CASE("regression - code sweep F235 destruction returns with pipe writers outside the job") {
        process_desc desc = child({"hold-writers", "destroy"});
        desc.timeoutSeconds = 10.0;
        const auto finished = process::run(desc);
        CONJURE_REQUIRE_OK(finished);
        CHECK_FALSE(finished->timedOut);
        CHECK(finished->exitCode == 0);
    }
#else
    TEST_CASE("regression - #377 a detached pipe writer cannot hold run or wait past the timeout") {
        for (const std::string_view mode : {"run", "wait"}) {
            CAPTURE(mode);
            process_desc desc = child({"detached-writers", std::string(mode)});
            // An independent limit on the helper bounds a regression in its own reader join.
            desc.timeoutSeconds = 10.0;
            const auto finished = process::run(desc);
            CONJURE_REQUIRE_OK(finished);
            CHECK_FALSE(finished->timedOut);
            CHECK(finished->exitCode == 0);
            CHECK(finished->standardOutput == "out");
            CHECK(finished->standardError == "err");
        }
    }

    TEST_CASE("regression - #377 destruction returns while a detached process holds both pipes") {
        process_desc desc = child({"detached-writers", "destroy"});
        desc.timeoutSeconds = 10.0;
        const auto finished = process::run(desc);
        CONJURE_REQUIRE_OK(finished);
        CHECK_FALSE(finished->timedOut);
        CHECK(finished->exitCode == 0);
    }
#endif

    TEST_CASE("process - a supervised launch can be cancelled before the child runs") {
        process_desc desc = child({"echo", "cancelled"});
        desc.superviseTree = true;
        desc.cancelLaunch = [] { return true; };
        CONJURE_CHECK_ERROR(process::start(desc), error_code::CANCELLED);
    }

    TEST_CASE("process - a supervised tree ends when its leader exits even with a pipe open") {
        process_desc desc = child({"spawn-sleeper", "60000"});
        desc.superviseTree = true;
        desc.timeoutSeconds = 10.0;
        const result<process_result> finished = process::run(desc);
        CONJURE_REQUIRE_OK(finished);
        CHECK_FALSE(finished->timedOut);
        CHECK(finished->exitCode == 0);
        CHECK(without_carriage_returns(finished->standardOutput) == "spawned\n");
    }

    TEST_CASE("process - a grandchild holding the output does not stall wait past the timeout") {
        process_desc desc = child({"spawn-sleeper", "60000"});
        desc.timeoutSeconds = 1.0;
        result<process> started = process::start(desc);
        CONJURE_REQUIRE_OK(started);
        // wait() enforces the deadline, measured from launch. Let the child report the spawn and exit
        // before calling it. The pipe held by the sleeper gets at most the original second, even if the
        // child was slow enough to use it all before we reached wait().
        wait_until_exited(started.value());
        std::string output = {};
        REQUIRE(testing::spin_until_polls([&] {
            started->read_output(output);
            return output.ends_with('\n');
        }));
        REQUIRE(without_carriage_returns(output) == "spawned\n");

        const steady_clock::time_point begin = steady_clock::now();
        const result<process_result> finished = started->wait();
        const f64 elapsed = seconds_since(begin);

        REQUIRE(finished.has_value());
        CHECK(elapsed < 10.0);
        CHECK(finished->timedOut);
        CHECK(finished->exitCode == 0);   // the child itself exited normally
        CHECK(finished->standardOutput.empty());
    }

    TEST_CASE("process - destroying a process whose grandchild holds the output returns promptly") {
        const steady_clock::time_point begin = steady_clock::now();
        {
            result<process> started = process::start(child({"spawn-sleeper", "60000"}));
            REQUIRE(started.has_value());
            wait_until_exited(started.value());
        }
        CHECK(seconds_since(begin) < 10.0);
    }

    TEST_CASE("process - kill reaches a grandchild after the child exited and unblocks wait") {
        result<process> started = process::start(child({"spawn-sleeper", "60000"}));
        REQUIRE(started.has_value());
        wait_until_exited(started.value());
        CHECK_FALSE(started->is_running());

        const steady_clock::time_point begin = steady_clock::now();
        started->kill();
        const result<process_result> finished = started->wait();

        REQUIRE(finished.has_value());
        CHECK(seconds_since(begin) < 10.0);
        CHECK_FALSE(finished->timedOut);
        CHECK(finished->exitCode == 0);
        CHECK(without_carriage_returns(finished->standardOutput) == "spawned\n");
    }

    TEST_CASE("regression - code sweep F233: a pipe reader runs on a named dedicated thread") {
        const std::array<std::string_view, 3> names = {
            detail::STANDARD_OUTPUT_READER_NAME,
            detail::STANDARD_ERROR_READER_NAME,
            detail::COMBINED_READER_NAME,
        };
        for (const std::string_view name : names) {
            CAPTURE(name);
            // Linux keeps 15 bytes of a thread name; a longer one would show up cut short there.
            CHECK_FALSE(name.empty());
            CHECK(name.size() <= jobs::detail::MAX_POSIX_THREAD_NAME_LENGTH);

            detail::completion_latch done = {};
            std::thread::id drainThread = {};
            std::string osName = {};
            {
                detail::pipe_reader reader = {};
                reader.start(name, done, [&drainThread, &osName] {
                    drainThread = std::this_thread::get_id();
                    osName = jobs::detail::current_thread_name();
                });
                reader.join();
            }

            CHECK(done.is_complete());
            CHECK(drainThread != std::thread::id());
            CHECK(drainThread != std::this_thread::get_id());
            // What a debugger or a profiler shows for the thread, as the operating system reports it.
            CHECK(osName == name);
        }
        CHECK(names[0] != names[1]);
        CHECK(names[0] != names[2]);
        CHECK(names[1] != names[2]);
    }

    TEST_CASE("regression - code sweep F233: a child's captured pipes are drained by pipe_reader threads only") {
        // The case above shows what a pipe_reader is; this one shows that the process backends use it.
        // A backend that went back to a thread of its own would still capture everything, but it would
        // start fewer pipe_readers than it has pipes to drain. Windows drains each captured pipe on its
        // own thread, POSIX drains both on one.
        constexpr u64 READERS_FOR_TWO_PIPES = CONJURE_PLATFORM_WINDOWS == 1 ? 2 : 1;

        u64 before = detail::started_pipe_reader_count();
        const result<process_result> both = process::run(child({"both"}));
        REQUIRE(both.has_value());
        CHECK(without_carriage_returns(both->standardOutput) == "out\n");
        CHECK(without_carriage_returns(both->standardError) == "err\n");
        CHECK(detail::started_pipe_reader_count() == before + READERS_FOR_TWO_PIPES);

        // One pipe, however it is asked for, is one reader on every platform.
        before = detail::started_pipe_reader_count();
        process_desc merged = child({"both"});
        merged.mergeStderr = true;
        REQUIRE(process::run(merged).has_value());
        CHECK(detail::started_pipe_reader_count() == before + 1);

        before = detail::started_pipe_reader_count();
        process_desc outputOnly = child({"echo", "quiet"});
        outputOnly.captureStderr = false;
        REQUIRE(process::run(outputOnly).has_value());
        CHECK(detail::started_pipe_reader_count() == before + 1);

        before = detail::started_pipe_reader_count();
        process_desc errorOnly = child({"stderr", "only", "this"});
        errorOnly.captureStdout = false;
        errorOnly.captureStderr = true;
        REQUIRE(process::run(errorOnly).has_value());
        CHECK(detail::started_pipe_reader_count() == before + 1);

        // Nothing captured means no pipe and no thread at all.
        before = detail::started_pipe_reader_count();
        process_desc uncaptured = child({"exit", "0"});
        uncaptured.captureStdout = false;
        uncaptured.captureStderr = false;
        REQUIRE(process::run(uncaptured).has_value());
        CHECK(detail::started_pipe_reader_count() == before);

        // start() creates the readers, wait() only joins them.
        before = detail::started_pipe_reader_count();
        result<process> started = process::start(child({"both"}));
        REQUIRE(started.has_value());
        CHECK(detail::started_pipe_reader_count() == before + READERS_FOR_TWO_PIPES);
        REQUIRE(started->wait().has_value());
        CHECK(detail::started_pipe_reader_count() == before + READERS_FOR_TWO_PIPES);
    }

    TEST_CASE("pipe_reader - join waits for the drain function and the latch completes when it returns") {
        detail::completion_latch done = {};
        detail::pipe_reader reader = {};
        std::binary_semaphore entered(0);
        std::binary_semaphore release(0);
        std::atomic<bool> drained = false;

        CHECK_FALSE(reader.joinable());
        CHECK(done.is_complete());

        reader.start("test-reader", done, [&entered, &release, &drained] {
            entered.acquire();
            release.acquire();
            drained.store(true);
        });

        // Registered with the latch before the thread runs its first instruction.
        CHECK_FALSE(done.is_complete());
        CHECK(reader.joinable());
        entered.release();
        CHECK_FALSE(done.is_complete());
        CHECK_FALSE(drained.load());

        release.release();
        done.wait();
        CHECK(drained.load());
        CHECK(done.is_complete());

        // The latch arriving does not join: the owner still has to.
        CHECK(reader.joinable());
        reader.join();
        CHECK_FALSE(reader.joinable());
        reader.join();
        CHECK_FALSE(reader.joinable());
    }

    TEST_CASE("pipe_reader - a reader that was never started joins as a no-op and leaves the latch alone") {
        detail::completion_latch done = {};
        {
            detail::pipe_reader reader = {};
            CHECK_FALSE(reader.joinable());
            reader.join();
            CHECK_FALSE(reader.joinable());
        }
        CHECK(done.is_complete());
        CHECK(done.wait_until(steady_clock::now()));
    }

    TEST_CASE("pipe_reader - destruction joins a reader whose drain function returns") {
        detail::completion_latch done = {};
        std::atomic<bool> drained = false;
        std::binary_semaphore release(0);
        {
            detail::pipe_reader reader = {};
            reader.start("test-reader", done, [&release, &drained] {
                release.acquire();
                drained.store(true);
            });
            // What an owner does before it lets go of a reader: make the pipe end.
            release.release();
        }
        CHECK(drained.load());
        CHECK(done.is_complete());
    }

    TEST_CASE("pipe_reader - two readers share one latch, which completes when both have returned") {
        detail::completion_latch done = {};
        detail::pipe_reader first = {};
        detail::pipe_reader second = {};
        std::binary_semaphore releaseFirst(0);
        std::binary_semaphore releaseSecond(0);
        std::binary_semaphore firstReturning(0);
        std::thread::id firstThread = {};
        std::thread::id secondThread = {};

        first.start(detail::STANDARD_OUTPUT_READER_NAME, done, [&releaseFirst, &firstReturning, &firstThread] {
            releaseFirst.acquire();
            firstThread = std::this_thread::get_id();
            firstReturning.release();
        });
        second.start(detail::STANDARD_ERROR_READER_NAME, done, [&releaseSecond, &secondThread] {
            releaseSecond.acquire();
            secondThread = std::this_thread::get_id();
        });
        CHECK_FALSE(done.is_complete());

        releaseFirst.release();
        firstReturning.acquire();
        first.join();
        CHECK_FALSE(first.joinable());
        // One reader is still draining, so an owner waiting with a deadline is told so.
        CHECK_FALSE(done.is_complete());
        CHECK_FALSE(done.wait_until(steady_clock::now()));

        releaseSecond.release();
        done.wait();
        second.join();
        CHECK(done.is_complete());
        CHECK(firstThread != secondThread);
        CHECK(firstThread != std::this_thread::get_id());
        CHECK(secondThread != std::this_thread::get_id());
    }

    TEST_CASE("pipe_reader - an empty drain function and a second start assert and start nothing") {
        detail::completion_latch done = {};
        detail::pipe_reader reader = {};

        CONJURE_CHECK_ASSERTS(reader.start("test-reader", done, std::function<void()>()));
        CHECK_FALSE(reader.joinable());
        // Nothing was registered: a latch left waiting for a reader that never runs would hang wait().
        CHECK(done.is_complete());

        std::atomic<int> runs = 0;
        reader.start("test-reader", done, [&runs] {
            runs.fetch_add(1);
        });
        CONJURE_CHECK_ASSERTS(reader.start("test-reader", done, [&runs] {
            runs.fetch_add(100);
        }));
        reader.join();
        CHECK(runs.load() == 1);
        CHECK(done.is_complete());

        // A reader is started once in its life, also after it was joined.
        CONJURE_CHECK_ASSERTS(reader.start("test-reader", done, [&runs] {
            runs.fetch_add(100);
        }));
        CHECK(runs.load() == 1);
        CHECK(done.is_complete());
        CHECK_FALSE(reader.joinable());
    }

    TEST_CASE("process - children run one after another each get their own readers and lose no output") {
        // Every run creates its reader threads and joins them in wait(); a reader left behind or a latch
        // left waiting would show up as a hang or as output of one child in the result of the next.
        for (int index = 0; index < 8; ++index) {
            CAPTURE(index);
            process_desc desc = child({"both"});
            desc.mergeStderr = index % 2 == 1;
            const result<process_result> finished = process::run(desc);

            REQUIRE(finished.has_value());
            CHECK(finished->exitCode == 0);
            if (desc.mergeStderr) {
                CHECK(without_carriage_returns(finished->standardOutput) == "out\nerr\n");
                CHECK(finished->standardError.empty());
            } else {
                CHECK(without_carriage_returns(finished->standardOutput) == "out\n");
                CHECK(without_carriage_returns(finished->standardError) == "err\n");
            }
        }
    }
}
