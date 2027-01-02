#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"

#include "conjure/core/log.h"
#include "core/foundation/console_output.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <optional>
#include <regex>
#include <source_location>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

using namespace conjure;
using namespace conjure::core;

namespace {
    CONJURE_DEFINE_LOG_CATEGORY(LOG_TEST, "test");

    std::string read_file(const std::filesystem::path &path) {
        std::ifstream stream(path);
        std::stringstream contents = {};
        contents << stream.rdbuf();
        return contents.str();
    }
}

TEST_SUITE("core/log") {

    TEST_CASE("log - messages reach sinks with level, category and formatted text") {
        testing::log_capture capture = {};

        CONJURE_LOG_INFO(LOG_TEST, "hello {} {}", "world", 42);

        REQUIRE(capture.count() == 1);
        CHECK(capture.messages().front() == "hello world 42");
        CHECK(capture.messages(log_level::INFO).size() == 1);
    }

    TEST_CASE("log - messages carry source location, category name and thread id") {
        testing::log_capture quiet = {};
        log_message received = {};
        std::string receivedCategory = {};
        auto sink = std::make_shared<callback_log_sink>([&received, &receivedCategory](const log_message &message) {
            received = message;
            receivedCategory = std::string(message.category);
        });

        log::add_sink(sink);
        const int expectedLine = __LINE__ + 1;
        CONJURE_LOG_WARN(LOG_TEST, "located");
        log::remove_sink(sink);

        CHECK(received.level == log_level::WARN);
        CHECK(receivedCategory == "test");
        CHECK(received.line == expectedLine);
        CHECK(std::string_view(received.file) == __FILE__);
        CHECK(received.threadId == std::this_thread::get_id());
        CHECK(received.timestamp != std::chrono::system_clock::time_point{});
    }

    TEST_CASE("log - a label among the arguments tells the sinks what the message is about") {
        testing::log_capture capture = {};
        std::vector<log_subject> subjects = {};
        const auto sink = std::make_shared<callback_log_sink>([&subjects](const log_message &message) {
            subjects.push_back(message.subject);
        });
        const log_label first = {.text = "2:1 (Sphere)", .subject = {uuid::generate()}};
        const log_label second = {.text = "3:1 (Box)", .subject = {uuid::generate()}};

        log::add_sink(sink);
        CONJURE_LOG_INFO(LOG_TEST, "{} of {} hit {}", 1, first, second);
        CONJURE_LOG_WARN(LOG_TEST, "nothing {}", "named");
        CONJURE_LOG_WARN(LOG_TEST, "plain");
        log::remove_sink(sink);

        REQUIRE(subjects.size() == 3);
        CHECK(capture.messages().front() == "1 of 2:1 (Sphere) hit 3:1 (Box)");
        CHECK(subjects[0] == first.subject);
        CHECK(subjects[1].object.is_null());
        CHECK(subjects[2].object.is_null());
    }

    TEST_CASE("regression - code sweep F613 Distribution builds embed no absolute source path, other builds keep it") {
        // __FILE__ and std::source_location expand to the path the compiler was given, which CMake makes absolute,
        // so every shipped binary named the checkout of the machine that built it. Distribution compiles with the
        // options of cmake/ConjureDistributionPaths.cmake, which cut the source and build directories off; Debug
        // and Development keep the absolute path, so a log record or failure there stays clickable in an IDE. A tree
        // whose binaries ship (CONJURE_TRIM_BUILD_PATHS, the downloadable editor of ticket #101) cuts them off in
        // every configuration: tests/core/foundation/CMakeLists.txt defines CONJURE_TEST_TRIMMED_PATHS for both.
        testing::log_capture quiet = {};
        std::string recordFile = {};
        auto sink = std::make_shared<callback_log_sink>([&recordFile](const log_message &message) {
            recordFile = std::string(message.file);
        });
        log::add_sink(sink);
        CONJURE_LOG_WARN(LOG_TEST, "where am I");
        log::remove_sink(sink);

        const std::filesystem::path macroFile(__FILE__);
        const std::filesystem::path locationFile(std::source_location::current().file_name());
        const std::filesystem::path loggedFile(recordFile);
        CAPTURE(macroFile.string());
        CAPTURE(locationFile.string());
        CAPTURE(loggedFile.string());
#if CONJURE_TEST_TRIMMED_PATHS
        // This file lies in the source directory, so what remains is its path in the repository.
        constexpr std::string_view IN_REPOSITORY = "tests/core/foundation/test_log.cpp";
        CHECK_FALSE(macroFile.has_root_path());
        CHECK_FALSE(locationFile.has_root_path());
        CHECK_FALSE(loggedFile.has_root_path());
        CHECK(macroFile.generic_string() == IN_REPOSITORY);
        CHECK(locationFile.generic_string() == IN_REPOSITORY);
        CHECK(loggedFile.generic_string() == IN_REPOSITORY);
#else
        CHECK(macroFile.is_absolute());
        CHECK(locationFile.is_absolute());
        CHECK(loggedFile.is_absolute());
#endif
    }

    TEST_CASE("log - category level filters messages") {
        testing::log_capture capture = {};
        const log_level previous = LOG_TEST.level();

        LOG_TEST.set_level(log_level::WARN);
        CONJURE_LOG_INFO(LOG_TEST, "dropped");
        CONJURE_LOG_WARN(LOG_TEST, "kept");

        LOG_TEST.set_level(log_level::OFF);
        CHECK_FALSE(log::is_enabled(LOG_TEST, log_level::FATAL));
        CONJURE_LOG_FATAL(LOG_TEST, "dropped too");

        LOG_TEST.set_level(previous);

        REQUIRE(capture.count() == 1);
        CHECK(capture.messages().front() == "kept");
    }

    TEST_CASE("log - global level filters messages") {
        testing::log_capture capture = {};
        capture.allow_errors();

        log::set_global_level(log_level::ERR);
        CONJURE_LOG_WARN(LOG_TEST, "dropped");
        CONJURE_LOG_ERROR(LOG_TEST, "kept");
        log::set_global_level(log_level::TRACE);

        REQUIRE(capture.count() == 1);
        CHECK(capture.messages().front() == "kept");
        CHECK(log::global_level() == log_level::TRACE);
    }

    TEST_CASE("log - is_enabled respects both levels") {
        CHECK(log::is_enabled(LOG_TEST, log_level::INFO));
        CHECK_FALSE(log::is_enabled(LOG_TEST, log_level::OFF));

        log::set_global_level(log_level::FATAL);
        CHECK_FALSE(log::is_enabled(LOG_TEST, log_level::ERR));
        CHECK(log::is_enabled(LOG_TEST, log_level::FATAL));
        log::set_global_level(log_level::TRACE);
    }

    TEST_CASE("log - format arguments are only evaluated when the message is enabled") {
        testing::log_capture capture = {};
        int evaluations = 0;
        const auto count = [&evaluations] {
            return ++evaluations;
        };

        log::set_global_level(log_level::ERR);
        CONJURE_LOG_INFO(LOG_TEST, "{}", count());
        log::set_global_level(log_level::TRACE);
        CHECK(evaluations == 0);

        CONJURE_LOG_INFO(LOG_TEST, "{}", count());
        CHECK(evaluations == 1);
    }

    TEST_CASE("log - categories register themselves and can be adjusted by name") {
        log_category *found = log::find_category("test");
        REQUIRE(found == &LOG_TEST);

        CHECK(log::set_category_level("test", log_level::DEBUG));
        CHECK(LOG_TEST.level() == log_level::DEBUG);
        LOG_TEST.set_level(log_level::TRACE);

        CHECK_FALSE(log::set_category_level("does-not-exist", log_level::DEBUG));
        CHECK(log::find_category("does-not-exist") == nullptr);

        bool coreRegistered = false;
        for (const log_category *category : log::categories()) {
            if (category == &LOG_CORE) {
                coreRegistered = true;
            }
        }
        CHECK(coreRegistered);
    }

    TEST_CASE("log - scoped categories unregister on destruction and keep registration order") {
        const usize before = log::categories().size();
        {
            const log_category scoped("scoped-category", log_level::INFO);
            const std::vector<log_category *> all = log::categories();
            REQUIRE(all.size() == before + 1);
            CHECK(all.back() == &scoped);
            CHECK(log::find_category("scoped-category") == &scoped);
            CHECK(scoped.level() == log_level::INFO);
        }
        CHECK(log::categories().size() == before);
        CHECK(log::find_category("scoped-category") == nullptr);
    }

    TEST_CASE("log - level names round trip") {
        CHECK(to_string(log_level::TRACE) == "TRACE");
        CHECK(to_string(log_level::FATAL) == "FATAL");
        CHECK(to_string(log_level::OFF) == "OFF");
        CHECK(to_string(static_cast<log_level>(99)) == "UNKNOWN");
        CHECK(parse_log_level("warn") == log_level::WARN);
        CHECK(parse_log_level("ERROR") == log_level::ERR);
        CHECK(parse_log_level("Debug") == log_level::DEBUG);
        CHECK(parse_log_level("off") == log_level::OFF);

        constexpr std::array<log_level, 7> LEVELS = {
            log_level::TRACE, log_level::DEBUG, log_level::INFO, log_level::WARN,
            log_level::ERR,   log_level::FATAL, log_level::OFF,
        };
        for (const log_level level : LEVELS) {
            CAPTURE(to_string(level));
            CHECK(parse_log_level(to_string(level)) == level);
        }
    }

    TEST_CASE("regression - code sweep F209: parse_log_level reports an unknown name instead of OFF") {
        // An unknown name came back as log_level::OFF, the very value a real "off" parses to, so every caller
        // had to compare the text again to tell a typo from a request for silence (and one that forgot would
        // have switched logging off on a typo). The parser now says so itself.
        CHECK_FALSE(parse_log_level("bogus").has_value());
        CHECK_FALSE(parse_log_level("").has_value());
        CHECK(parse_log_level("bogus") != log_level::OFF);
        CHECK(parse_log_level("") != log_level::OFF);

        // Only the exact names match, whatever their case: no prefix, no padding, no enumerator spelling.
        constexpr std::array<std::string_view, 9> UNKNOWN = {
            "of", "offf", " off", "off ", "warning", "err", "inf", "UNKNOWN", "3",
        };
        for (const std::string_view name : UNKNOWN) {
            CAPTURE(name);
            CHECK(parse_log_level(name) == std::nullopt);
        }

        // OFF is still a level of its own, in any case.
        const std::optional<log_level> off = parse_log_level("OfF");
        REQUIRE(off.has_value());
        CHECK(*off == log_level::OFF);
    }

    TEST_CASE("log - file sink writes formatted lines and can append") {
        testing::log_capture quiet = {};
        testing::temp_directory directory("core_log");
        const std::filesystem::path path = directory.path() / "logs" / "engine.log";

        {
            auto sink = std::make_shared<file_log_sink>(path);
            REQUIRE(sink->is_open());
            log::add_sink(sink);
            CONJURE_LOG_INFO(LOG_TEST, "to file");
            log::flush();
            log::remove_sink(sink);
        }
        CHECK(read_file(path).find("[INFO ] [test] to file") != std::string::npos);

        {
            auto appending = std::make_shared<file_log_sink>(path, false);
            REQUIRE(appending->is_open());
            log::add_sink(appending);
            CONJURE_LOG_WARN(LOG_TEST, "appended");
            log::remove_sink(appending);
        }
        const std::string appended = read_file(path);
        CHECK(appended.find("to file") != std::string::npos);
        CHECK(appended.find("[WARN ] [test] appended") != std::string::npos);

        {
            auto truncating = std::make_shared<file_log_sink>(path, true);
            REQUIRE(truncating->is_open());
        }
        CHECK(read_file(path).empty());
    }

    TEST_CASE("log - file sink on an unwritable path reports not open and drops messages") {
        testing::log_capture quiet = {};
        testing::temp_directory directory("core_log_bad");
        const std::filesystem::path blocker = directory.write_file("not_a_directory", "x");

        auto sink = std::make_shared<file_log_sink>(blocker / "engine.log");
        CHECK_FALSE(sink->is_open());

        log::add_sink(sink);
        CONJURE_LOG_INFO(LOG_TEST, "dropped silently");
        sink->flush();
        log::remove_sink(sink);
        CHECK(true);
    }

    TEST_CASE("regression - code sweep F721 a file sink puts every line on disk as it is written, below ERROR too") {
        // The sink flushed from ERROR up only: a process killed after a WARN left the file cut mid-line, and a
        // reader of the file while the editor ran saw nothing of the last lines (real-window run RW1).
        testing::log_capture quiet = {};
        testing::temp_directory directory("core_log_flush");
        const std::filesystem::path path = directory.path() / "engine.log";
        const std::shared_ptr<file_log_sink> sink = std::make_shared<file_log_sink>(path);
        REQUIRE(sink->is_open());

        log::add_sink(sink);
        CONJURE_LOG_INFO(LOG_TEST, "info line");
        CONJURE_LOG_WARN(LOG_TEST, "warn line");
        // Read while the sink is open and nobody flushed it: what a crash or a kill at this point leaves.
        const std::string contents = read_file(path);
        log::remove_sink(sink);

        CHECK(contents.find("[INFO ] [test] info line\n") != std::string::npos);
        CHECK(contents.find("[WARN ] [test] warn line\n") != std::string::npos);
    }

    TEST_CASE("log - hold_log_file shares one sink per file and the last release removes it") {
        testing::log_capture quiet = {};
        testing::temp_directory directory("core_log_hold");
        const std::filesystem::path path = directory.path() / "logs" / "engine.log";
        const std::filesystem::path otherSpelling = directory.path() / "logs" / "." / ".." / "logs" / "engine.log";

        std::shared_ptr<file_log_sink> first = log::hold_log_file(path);
        std::shared_ptr<file_log_sink> second = log::hold_log_file(otherSpelling);
        REQUIRE(first != nullptr);
        CHECK(first->is_open());
        CHECK(first == second);

        CONJURE_LOG_WARN(LOG_TEST, "held twice");
        log::release_log_file(first);
        CONJURE_LOG_WARN(LOG_TEST, "held once");
        log::release_log_file(second);
        CONJURE_LOG_WARN(LOG_TEST, "not held");
        // No hold is left: a further release changes nothing.
        log::release_log_file(second);
        first.reset();
        second.reset();

        const std::string contents = read_file(path);
        const std::string_view heldTwice = "[WARN ] [test] held twice\n";
        const usize firstLine = contents.find(heldTwice);
        REQUIRE(firstLine != std::string::npos);
        // One sink for both holds: the line is in the file once, not once per hold.
        CHECK(contents.find(heldTwice, firstLine + heldTwice.size()) == std::string::npos);
        CHECK(contents.find("[WARN ] [test] held once\n") != std::string::npos);
        CHECK(contents.find("not held") == std::string::npos);
    }

    TEST_CASE("regression - code sweep F190 a log file in a folder past MAX_PATH is written") {
        testing::log_capture quiet = {};
        const testing::temp_directory directory("core_log_long");
        const std::filesystem::path folder = testing::long_directory(directory, testing::PAST_MAX_PATH);
        // The sink makes the last folder itself.
        const std::filesystem::path path = folder / "logs" / "run.log";
        std::shared_ptr<file_log_sink> sink = log::hold_log_file(path);
        REQUIRE(sink != nullptr);
        CONJURE_LOG_WARN(LOG_TEST, "from a deep folder");
        log::release_log_file(sink);
        sink.reset();

        CHECK(read_file(testing::extended_length_path(path)).find("from a deep folder") != std::string::npos);
    }

    TEST_CASE("log - hold_log_file empties a file only the first time the process opens it") {
        testing::log_capture quiet = {};
        testing::temp_directory directory("core_log_hold_append");
        const std::filesystem::path path = directory.write_file("engine.log", "left by an earlier run\n");

        std::shared_ptr<file_log_sink> sink = log::hold_log_file(path);
        REQUIRE(sink != nullptr);
        CHECK(read_file(path).empty());
        CONJURE_LOG_WARN(LOG_TEST, "first hold");
        log::release_log_file(sink);
        sink.reset();

        // Every hold was given back and the sink is gone; the next hold opens the file again and appends.
        sink = log::hold_log_file(path);
        REQUIRE(sink != nullptr);
        CONJURE_LOG_WARN(LOG_TEST, "second hold");
        log::release_log_file(sink);
        sink.reset();

        const std::string contents = read_file(path);
        CHECK(contents.find("left by an earlier run") == std::string::npos);
        const usize firstHold = contents.find("[WARN ] [test] first hold\n");
        const usize secondHold = contents.find("[WARN ] [test] second hold\n");
        REQUIRE(firstHold != std::string::npos);
        REQUIRE(secondHold != std::string::npos);
        CHECK(firstHold < secondHold);
    }

    TEST_CASE("log - hold_log_file takes back a released sink that a write still uses") {
        testing::log_capture quiet = {};
        testing::temp_directory directory("core_log_hold_reuse");
        const std::filesystem::path path = directory.path() / "engine.log";

        const std::shared_ptr<file_log_sink> kept = log::hold_log_file(path);
        REQUIRE(kept != nullptr);
        log::release_log_file(kept);
        // 'kept' stands for a write still in progress on the released sink: a new sink would have the file open
        // a second time beside it.
        const std::shared_ptr<file_log_sink> again = log::hold_log_file(path);
        CHECK(again == kept);
        log::release_log_file(again);
    }

    TEST_CASE("log - hold_log_file matches another name of a held file") {
        testing::log_capture quiet = {};
        testing::temp_directory directory("core_log_hold_link");
        const std::filesystem::path path = directory.path() / "engine.log";

        const std::shared_ptr<file_log_sink> held = log::hold_log_file(path);
        REQUIRE(held != nullptr);
        REQUIRE(held->is_open());
        std::filesystem::path otherName = {};
        std::string unavailable = {};
        std::error_code failure = {};
        SUBCASE("a hard link") {
            otherName = directory.path() / "linked.log";
            std::filesystem::create_hard_link(path, otherName, failure);
            if (failure) {
                unavailable = "this volume makes no hard links (" + failure.message() + ")";
            }
        }
        SUBCASE("a symbolic link") {
            otherName = directory.path() / "symbolic.log";
            // Windows makes one only in developer mode or for an administrator.
            std::filesystem::create_symlink(path, otherName, failure);
            if (failure) {
                unavailable = "this process makes no symbolic links here (" + failure.message() + ")";
            }
        }
        SUBCASE("another letter case on a case-insensitive volume") {
            otherName = directory.path() / "ENGINE.LOG";
            // Linux volumes, and macOS and Windows folders made case-sensitive, tell the two names apart.
            if (!std::filesystem::exists(otherName, failure)) {
                unavailable = "this volume tells letter cases apart";
            }
        }
        if (!unavailable.empty()) {
            log::release_log_file(held);
            MESSAGE(unavailable, ": the case did not run");
            return;
        }
        const std::shared_ptr<file_log_sink> other = log::hold_log_file(otherName);
        CHECK(other == held);
        log::release_log_file(other);
        log::release_log_file(held);
    }

    TEST_CASE("log - hold_log_file empties a file the first time it opens it, after a hold that could not") {
        testing::log_capture quiet = {};
        testing::temp_directory directory("core_log_hold_retry");
        const std::filesystem::path blocker = directory.write_file("logs", "x");
        const std::filesystem::path path = blocker / "engine.log";

        // 'logs' is a file, so the first hold cannot open the file below it; 'closed' stays alive past the release.
        const std::shared_ptr<file_log_sink> closed = log::hold_log_file(path);
        REQUIRE(closed != nullptr);
        CHECK_FALSE(closed->is_open());
        log::release_log_file(closed);

        // The folder appears, with a file an earlier run left there.
        std::error_code failure = {};
        std::filesystem::remove(blocker, failure);
        REQUIRE_FALSE(failure);
        std::filesystem::create_directory(blocker, failure);
        REQUIRE_FALSE(failure);
        {
            std::ofstream stale(path, std::ios::binary);
            REQUIRE(stale.is_open());
            stale << "left by an earlier run\n";
        }

        const std::shared_ptr<file_log_sink> opened = log::hold_log_file(path);
        REQUIRE(opened != nullptr);
        CHECK(opened != closed);
        CHECK(opened->is_open());
        CONJURE_LOG_WARN(LOG_TEST, "first line this process wrote");
        log::release_log_file(opened);

        const std::string contents = read_file(path);
        CHECK(contents.find("left by an earlier run") == std::string::npos);
        CHECK(contents.find("[WARN ] [test] first line this process wrote\n") != std::string::npos);
    }

    TEST_CASE("log - hold_log_file of an empty path holds nothing and release_log_file ignores what it did not hold") {
        testing::log_capture quiet = {};
        testing::temp_directory directory("core_log_hold_none");
        const std::filesystem::path path = directory.path() / "engine.log";

        CHECK(log::hold_log_file({}) == nullptr);
        log::release_log_file(nullptr);

        // A sink added by hand is not a hold: release_log_file leaves it installed.
        const std::shared_ptr<file_log_sink> added = std::make_shared<file_log_sink>(path);
        REQUIRE(added->is_open());
        log::add_sink(added);
        log::release_log_file(added);
        CONJURE_LOG_WARN(LOG_TEST, "still installed");
        log::remove_sink(added);
        CHECK(read_file(path).find("[WARN ] [test] still installed\n") != std::string::npos);
    }

    TEST_CASE("log - hold_log_file of an unwritable path yields a closed sink that drops messages") {
        testing::log_capture quiet = {};
        testing::temp_directory directory("core_log_hold_bad");
        const std::filesystem::path blocker = directory.write_file("not_a_directory", "x");

        const std::shared_ptr<file_log_sink> sink = log::hold_log_file(blocker / "engine.log");
        REQUIRE(sink != nullptr);
        CHECK_FALSE(sink->is_open());
        CONJURE_LOG_WARN(LOG_TEST, "dropped");
        log::release_log_file(sink);
        CHECK(read_file(blocker) == "x");
    }

    TEST_CASE("log - clear_sinks leaves a held file to its holders and the next hold installs it again") {
        testing::log_capture quiet = {};
        testing::temp_directory directory("core_log_hold_clear");
        const std::filesystem::path path = directory.path() / "engine.log";

        const std::shared_ptr<file_log_sink> first = log::hold_log_file(path);
        REQUIRE(first != nullptr);
        log::clear_sinks();
        CONJURE_LOG_WARN(LOG_TEST, "while cleared");
        const std::shared_ptr<file_log_sink> second = log::hold_log_file(path);
        CHECK(second == first);
        CONJURE_LOG_WARN(LOG_TEST, "installed again");
        log::release_log_file(second);
        log::release_log_file(first);

        const std::string contents = read_file(path);
        CHECK(contents.find("while cleared") == std::string::npos);
        CHECK(contents.find("[WARN ] [test] installed again\n") != std::string::npos);
    }

    TEST_CASE("log - lines written while holds of the file come and go stay whole") {
        testing::log_capture quiet = {};
        testing::temp_directory directory("core_log_hold_threads");
        const std::filesystem::path path = directory.path() / "engine.log";
        constexpr int THREAD_COUNT = 4;
        constexpr int PER_THREAD = 300;
        constexpr int HOLD_ROUNDS = 100;

        std::shared_ptr<file_log_sink> held = log::hold_log_file(path);
        REQUIRE(held != nullptr);
        std::vector<std::thread> threads = {};
        for (int threadIndex = 0; threadIndex < THREAD_COUNT; ++threadIndex) {
            threads.emplace_back([threadIndex] {
                for (int index = 0; index < PER_THREAD; ++index) {
                    CONJURE_LOG_WARN(LOG_TEST, "worker {} line {}", threadIndex, index);
                }
            });
        }
        // Meanwhile the file is given back and held again, as the editor's engines do across restarts. This thread
        // logs after every hold: all worker lines can pass while nobody holds the file, but these cannot.
        for (int round = 0; round < HOLD_ROUNDS; ++round) {
            log::release_log_file(held);
            held = log::hold_log_file(path);
            CONJURE_LOG_WARN(LOG_TEST, "holder line {}", round);
        }
        for (std::thread &thread : threads) {
            thread.join();
        }
        log::release_log_file(held);
        held.reset();

        // Lines a worker logged while nobody held the file are not in it; every line that is must be whole, and
        // the holder's lines must all be there, in order.
        const std::string contents = read_file(path);
        REQUIRE_FALSE(contents.empty());
        CHECK(contents.back() == '\n');
        const std::regex wholeLine(R"(\d{2}:\d{2}:\d{2}\.\d{3} \[WARN \] \[test\] (?:worker \d+|holder) line \d+)");
        std::istringstream lines(contents);
        std::string line = {};
        int holderLines = 0;
        while (std::getline(lines, line)) {
            CAPTURE(line);
            CHECK(std::regex_match(line, wholeLine));
            if (line.find("] holder line ") != std::string::npos) {
                CHECK(line.ends_with(std::format("] holder line {}", holderLines)));
                ++holderLines;
            }
        }
        CHECK(holderLines == HOLD_ROUNDS);
    }

    TEST_CASE("log - callback sink receives messages and sinks can be removed") {
        testing::log_capture quiet = {};
        int received = 0;
        auto sink = std::make_shared<callback_log_sink>([&received](const log_message &) {
            ++received;
        });

        log::add_sink(sink);
        CONJURE_LOG_INFO(LOG_TEST, "one");
        log::remove_sink(sink);
        CONJURE_LOG_INFO(LOG_TEST, "two");

        CHECK(received == 1);
    }

    TEST_CASE("log - null sinks are ignored and unknown sinks can be removed") {
        testing::log_capture capture = {};

        log::add_sink(nullptr);
        auto unknown = std::make_shared<callback_log_sink>([](const log_message &) {});
        log::remove_sink(unknown);

        CONJURE_LOG_INFO(LOG_TEST, "still works");
        CHECK(capture.count() == 1);
    }

    TEST_CASE("log - clear_sinks removes every sink") {
        testing::log_capture outer = {};
        int received = 0;
        auto sink = std::make_shared<callback_log_sink>([&received](const log_message &) {
            ++received;
        });
        log::add_sink(sink);

        log::clear_sinks();
        CONJURE_LOG_INFO(LOG_TEST, "after clear");

        CHECK(received == 0);
        CHECK(outer.count() == 0);
    }

    TEST_CASE("regression - F208 F251 F581 delivering and flushing a log message allocates nothing for the sinks") {
        class counting_sink final : public log_sink {
            public:
                int mWrites = 0;
                int mFlushes = 0;

            public:
                void write(const log_message &) override {
                    ++mWrites;
                }

                void flush() override {
                    ++mFlushes;
                }
        };

        // Measure delivery only. The usual log_capture grows a vector, and the console formats a line.
        const bool wasEnabled = log::console_enabled();
        log::set_console_enabled(false);
        const auto sink = std::make_shared<counting_sink>();
        log::add_sink(sink);
        CONJURE_CHECK_NO_ALLOCATIONS(log::write(LOG_TEST, log_level::INFO, __FILE__, __LINE__, "fixed"));
        CONJURE_CHECK_NO_ALLOCATIONS(log::flush());
        log::remove_sink(sink);
        log::set_console_enabled(wasEnabled);
        CHECK(sink->mWrites == 1);
        CHECK(sink->mFlushes == 1);
    }

    TEST_CASE("log - a sink may log and change the sink list from inside write") {
        testing::log_capture capture = {};
        std::shared_ptr<callback_log_sink> reentrant = nullptr;
        int inner = 0;
        reentrant = std::make_shared<callback_log_sink>([&inner, &reentrant](const log_message &message) {
            if (message.text == "outer") {
                ++inner;
                CONJURE_LOG_INFO(LOG_TEST, "inner");
                log::remove_sink(reentrant);
            }
        });

        log::add_sink(reentrant);
        CONJURE_LOG_INFO(LOG_TEST, "outer");
        CONJURE_LOG_INFO(LOG_TEST, "outer");

        CHECK(inner == 1);
        CHECK(capture.contains("inner"));
    }

    TEST_CASE("regression - F721 each console line reaches a buffered stream before the next write") {
        testing::temp_directory directory("core_log_flush");
        const std::filesystem::path path = directory.file("console.txt");
        std::array<char, 4096> buffer = {};
        std::FILE &file = CONJURE_REQUIRE_NOT_NULL(std::fopen(path.string().c_str(), "wb"));
        CHECK(std::setvbuf(&file, buffer.data(), _IOFBF, buffer.size()) == 0);

        const log_message info = {.level = log_level::INFO, .category = "test", .text = "first"};
        const log_message warn = {.level = log_level::WARN, .category = "test", .text = "second"};
        core::detail::write_console_line(&file, info, false);
        const std::string first = format_log_line(info) + "\n";
        CHECK(read_file(path) == first);
        core::detail::write_console_line(&file, warn, false);
        CHECK(read_file(path) == first + format_log_line(warn) + "\n");
        CHECK(std::fclose(&file) == 0);
    }

    TEST_CASE(
      "regression - sweep-2026-11-12 F253: console sink routes WARN and above to stderr and colours only when asked"
    ) {
        CHECK(core::detail::console_stream_for(log_level::TRACE) == stdout);
        CHECK(core::detail::console_stream_for(log_level::DEBUG) == stdout);
        CHECK(core::detail::console_stream_for(log_level::INFO) == stdout);
        CHECK(core::detail::console_stream_for(log_level::WARN) == stderr);
        CHECK(core::detail::console_stream_for(log_level::ERR) == stderr);
        CHECK(core::detail::console_stream_for(log_level::FATAL) == stderr);

        log_message info = {};
        info.level = log_level::INFO;
        info.category = "test";
        info.text = "plain line";
        info.timestamp = std::chrono::system_clock::now();
        log_message failure = info;
        failure.level = log_level::ERR;
        failure.text = "coloured line";

        testing::temp_directory directory("core_log_console");
        const std::filesystem::path path = directory.file("console.txt");
        std::FILE *file = std::fopen(path.string().c_str(), "wb");
        REQUIRE(file != nullptr);

        core::detail::write_console_line(file, info, false);
        core::detail::write_console_line(file, failure, true);

        // Read before closing so both complete lines must already be visible.
        const std::string plainLine = format_log_line(info) + "\n";
        const std::string colouredLine = "\x1b[31m" + format_log_line(failure) + "\x1b[0m\n";
        CHECK(read_file(path) == plainLine + colouredLine);
        std::fclose(file);

        // The sink itself, plain and coloured, on the process's console.
        console_log_sink plain(false);
        plain.write(info);
        plain.flush();
        console_log_sink coloured(true);
        coloured.write(info);
        coloured.flush();
    }

    TEST_CASE("log - console can be disabled and re-enabled") {
        const bool before = log::console_enabled();
        log::set_console_enabled(!before);
        CHECK(log::console_enabled() == !before);
        log::set_console_enabled(before);
        CHECK(log::console_enabled() == before);
    }

    TEST_CASE("log - logging from many threads delivers every message exactly once") {
        testing::log_capture capture = {};
        constexpr int THREAD_COUNT = 8;
        constexpr int PER_THREAD = 500;

        std::vector<std::thread> threads = {};
        for (int threadIndex = 0; threadIndex < THREAD_COUNT; ++threadIndex) {
            threads.emplace_back([threadIndex] {
                for (int index = 0; index < PER_THREAD; ++index) {
                    CONJURE_LOG_INFO(LOG_TEST, "thread {} message {}", threadIndex, index);
                }
            });
        }
        for (std::thread &thread : threads) {
            thread.join();
        }

        CHECK(capture.count() == static_cast<usize>(THREAD_COUNT * PER_THREAD));
    }

    TEST_CASE("log - format_log_line produces the documented layout") {
        log_message message = {};
        message.level = log_level::WARN;
        message.category = "renderer";
        message.text = "low memory";
        message.timestamp = std::chrono::system_clock::now();

        const std::string line = format_log_line(message);
        REQUIRE(line.size() > 12);
        CHECK(line[2] == ':');
        CHECK(line[5] == ':');
        CHECK(line[8] == '.');
        CHECK(line[12] == ' ');
        CHECK(line.find("[WARN ] [renderer] low memory") != std::string::npos);

        message.level = log_level::ERR;
        CHECK(format_log_line(message).find("[ERROR] [renderer]") != std::string::npos);
        message.level = log_level::FATAL;
        CHECK(format_log_line(message).find("[FATAL] [renderer]") != std::string::npos);
    }

    TEST_CASE("log - format_log_line zero-pads the time of day") {
        log_message message = {};
        message.level = log_level::INFO;
        message.category = "c";
        message.text = "t";
        // Epoch + 5 seconds; whatever the local offset, minutes and seconds stay small.
        message.timestamp = std::chrono::system_clock::time_point(std::chrono::seconds(5));

        const std::string line = format_log_line(message);
        CHECK(line.substr(3, 6) == "00:05.");
        CHECK(line.substr(9, 3) == "000");
    }

    TEST_CASE("log - format_log_time writes the time a log line begins with, allocating nothing") {
        // Epoch + 5.042 seconds: the seconds and milliseconds do not depend on the local offset.
        log_message message = {};
        message.timestamp = std::chrono::system_clock::time_point(std::chrono::milliseconds(5042));
        std::array<char, LOG_TIME_LENGTH> text = {};
        REQUIRE(format_log_time(message.timestamp, text) == LOG_TIME_LENGTH);
        const std::string_view written(text.data(), text.size());
        CHECK(written.substr(6) == "05.042");
        CHECK(written[2] == ':');
        CHECK(written[5] == ':');
        CHECK(format_log_line(message).substr(0, LOG_TIME_LENGTH) == written);

        // A longer buffer: only its front is written.
        std::array<char, LOG_TIME_LENGTH + 4> longer = {};
        longer.fill('x');
        CHECK(format_log_time(message.timestamp, longer) == LOG_TIME_LENGTH);
        CHECK(std::string_view(longer.data(), LOG_TIME_LENGTH) == written);
        CHECK(std::string_view(longer.data() + LOG_TIME_LENGTH, 4) == "xxxx");

        // The view that shows a time every frame (the editor's console) must not allocate; the first conversion may
        // set the C library's time zone up, so it runs before the check.
        CONJURE_CHECK_NO_ALLOCATIONS((void) format_log_time(message.timestamp, text));
    }

    TEST_CASE("log - format_log_time writes nothing into a buffer too short and floors a time before the epoch") {
        std::array<char, LOG_TIME_LENGTH - 1> shorter = {};
        shorter.fill('x');
        const std::chrono::system_clock::time_point time(std::chrono::milliseconds(5042));
        CHECK(format_log_time(time, shorter) == 0);
        CHECK(std::string_view(shorter.data(), shorter.size()) == "xxxxxxxxxxx");
        CHECK(format_log_time(time, std::span<char>()) == 0);

        // One millisecond before the epoch is the last millisecond of the second before it, never "-01".
        std::array<char, LOG_TIME_LENGTH> text = {};
        REQUIRE(format_log_time(std::chrono::system_clock::time_point(std::chrono::milliseconds(-1)), text) ==
          LOG_TIME_LENGTH);
        CHECK(std::string_view(text.data() + 8, 4) == ".999");
    }

    TEST_CASE("regression - phase4a data-10 format_log_time writes a whole time of day before the epoch") {
        // The Windows runtime refuses to convert a time before the epoch to local time; the time is then its UTC time
        // of day. Either way the hours, minutes and seconds are digits in range, and the second before the epoch is
        // the 59th of its minute in every time zone (their offsets are whole minutes), whatever its hour.
        std::array<char, LOG_TIME_LENGTH> text = {};
        const std::chrono::system_clock::time_point before(std::chrono::milliseconds(-1));
        REQUIRE(format_log_time(before, text) == LOG_TIME_LENGTH);
        const std::string_view written(text.data(), text.size());
        CAPTURE(written);
        for (const usize digit : {0u, 1u, 3u, 4u, 6u, 7u, 9u, 10u, 11u}) {
            CAPTURE(digit);
            CHECK(written[digit] >= '0');
            CHECK(written[digit] <= '9');
        }
        CHECK(written[2] == ':');
        CHECK(written[5] == ':');
        CHECK(written[8] == '.');
        CHECK(written.substr(0, 2) <= "23");
        CHECK(written.substr(3, 2) <= "59");
        CHECK(written.substr(6) == "59.999");
        CONJURE_CHECK_NO_ALLOCATIONS((void) format_log_time(before, text));
    }
}
