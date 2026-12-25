// Shared doctest entry point of every Conjure test executable (docs/design/08_testing.md 3.1).
//
// Compiled into each test executable by conjure_add_test_module(), never into the support library:
// the compile definitions it reads (CONJURE_TEST_*_ROOT, CONJURE_TEST_EXECUTABLE_NAME) are set per
// executable, and the doctest listener below must be registered from an object the linker keeps.
//
//   1. --conjure-* arguments (environment variables as fallback) -> test_environment
//   2. quiet console: the ring-buffer sink replaces the console sink; a doctest listener prints the
//      ring when a case fails
//   3. the assert handler records inside expect_assert scopes and fails the case (then aborts)
//      otherwise
//   4. seed the default random engine, designate the main thread, print "seed=<n> threads=<n>" to
//      stderr (stdout belongs to the reporter: xml and junit documents must stay well formed), warm
//      doctest's per-thread INFO stack so message macros do not look like leaks to memory_guard, run

#define DOCTEST_CONFIG_IMPLEMENT
#include "conjure/testing/doctest.h"

#include "conjure/testing/assert_capture.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/test_environment.h"

#include "conjure/core/assert.h"
#include "conjure/core/jobs/main_thread.h"
#include "conjure/core/log.h"
#include "conjure/core/random.h"
#include "conjure/core/types.h"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

#ifndef CONJURE_TEST_EXECUTABLE_NAME
    #define CONJURE_TEST_EXECUTABLE_NAME "conjure_tests"
#endif
#ifndef CONJURE_TEST_REPO_ASSET_ROOT
    #define CONJURE_TEST_REPO_ASSET_ROOT ""
#endif
#ifndef CONJURE_TEST_DOWNLOADED_ASSET_ROOT
    #define CONJURE_TEST_DOWNLOADED_ASSET_ROOT ""
#endif
#ifndef CONJURE_TEST_OUTPUT_ROOT
    #define CONJURE_TEST_OUTPUT_ROOT ""
#endif
#ifndef CONJURE_TEST_TEMP_ROOT
    #define CONJURE_TEST_TEMP_ROOT ""
#endif
#ifndef CONJURE_TEST_GOLDEN_IMAGES
    #define CONJURE_TEST_GOLDEN_IMAGES 0
#endif

using namespace conjure;
using namespace conjure::testing;

namespace {

    /*=======================================================================*/
    /*=======================================================================*/
    // Listener: dumps the captured log when a case fails

    // Only a real run calls test_run_end. A discovery query with an empty result is legitimate.
    bool sNoMatchingCases = false;
#if defined(CONJURE_TEST_DOTNET_LAST)
    // --no-exitcode can make a failed run return zero. Report the actual verdict either way.
    bool sLastRunFailed = false;
#endif

    class conjure_listener final : public doctest::IReporter {
        private:
            std::vector<doctest::SubcaseSignature> mPrevious = {};
            std::vector<doctest::SubcaseSignature> mEntered = {};
            bool mHasPrevious = false;
            bool mStalled = false;

        public:
            explicit conjure_listener(const doctest::ContextOptions &) {}
            ~conjure_listener() override = default;

        public:
            void report_query(const doctest::QueryData &) override {}
            void test_run_start() override {}
            void test_run_end(const doctest::TestRunStats &stats) override {
                // doctest counts matched cases before applying the first/last range of a shard.
                sNoMatchingCases = stats.numTestCasesPassingFilters == 0;
#if defined(CONJURE_TEST_DOTNET_LAST)
                sLastRunFailed = stats.numTestCasesFailed != 0;
#endif
            }

            void test_case_start(const doctest::TestCaseData &) override {
                mPrevious.clear();
                mEntered.clear();
                mHasPrevious = false;
                mStalled = false;
                // Re-register the ring in case a test cleared the sink list, then start clean.
                detail::install_global_log_ring(detail::global_log_ring_capacity());
                detail::clear_global_log_ring();
            }

            void subcase_start(const doctest::SubcaseSignature &subcase) override {
                mEntered.push_back(subcase);
            }

            void test_case_reenter(const doctest::TestCaseData &test) override {
                // Only compare completed passes for which doctest schedules another. A REQUIRE before the
                // planned branch can leave even an empty path repeating. A signature includes file, line and
                // name, so siblings generated on one line and siblings with identical names stay distinct.
                if (mHasPrevious && mEntered == mPrevious) {
                    // doctest 2.4.11 checks this stack immediately after the listener returns. Cancel just
                    // this case's next pass. Throwing here would escape the test runner's exception handler.
                    doctest::detail::g_cs->nextSubcaseStack.clear();
                    mStalled = true;
                    std::fprintf(
                      stderr,
                      "%s: repeated the same subcase path. Two groups of SUBCASEs in a row run separately. "
                      "Nest them.\n",
                      test.m_name
                    );
                    return;
                }
                mHasPrevious = true;
                mPrevious.swap(mEntered);
                mEntered.clear();
            }

            void test_case_end(const doctest::CurrentTestCaseStats &stats) override {
                // The runner counted an ordinary failed REQUIRE already. An expected failure decorator can
                // forgive an assertion, but a stalled traversal is a harness failure in its own right.
                if (mStalled && stats.testCaseSuccess) {
                    doctest::detail::ContextState &state = *doctest::detail::g_cs;
                    state.testCaseSuccess = false;
                    state.failure_flags = doctest::TestCaseFailureReason::AssertFailure;
                    ++state.numTestCasesFailed;
                }
                if (stats.testCaseSuccess) {
                    return;
                }
                const std::vector<std::string> lines = detail::global_log_ring_lines();
                if (lines.empty()) {
                    return;
                }
                std::fputs("--- log captured during the failed test case ---\n", stderr);
                for (const std::string &line : lines) {
                    std::fputs(line.c_str(), stderr);
                    std::fputc('\n', stderr);
                }
                std::fflush(stderr);
            }

            void test_case_exception(const doctest::TestCaseException &) override {}
            void subcase_end() override {}
            void log_assert(const doctest::AssertData &) override {}
            void log_message(const doctest::MessageData &) override {}
            void test_case_skipped(const doctest::TestCaseData &) override {}
    };

    REGISTER_LISTENER("conjure", 1, conjure_listener);


    /*=======================================================================*/
    /*=======================================================================*/
    // Argument and environment parsing

    constexpr usize LOG_RING_CAPACITY = 4096;

    std::optional<u64> parse_u64(std::string_view text) {
        int base = 10;
        if (text.starts_with("0x") || text.starts_with("0X")) {
            text.remove_prefix(2);
            base = 16;
        }
        if (text.empty()) {
            return std::nullopt;
        }

        u64 value = 0;
        const std::from_chars_result parsed = std::from_chars(text.data(), text.data() + text.size(), value, base);
        if (parsed.ec != std::errc() || parsed.ptr != text.data() + text.size()) {
            return std::nullopt;
        }
        return value;
    }

    std::optional<std::string> environment_variable(const char *name) {
        const char *value = std::getenv(name);
        if (value == nullptr || *value == '\0') {
            return std::nullopt;
        }
        return std::string(value);
    }

    bool environment_flag(const char *name) {
        const std::optional<std::string> value = environment_variable(name);
        return value.has_value() && *value != "0" && *value != "false" && *value != "FALSE";
    }

    u32 default_thread_count() {
        const u32 hardware = std::thread::hardware_concurrency();
        return std::clamp<u32>(hardware == 0 ? 2 : hardware, 2, 8);
    }

    std::filesystem::path existing_directory_or_empty(const char *path) {
        if (*path == '\0') {
            return {};
        }
        std::error_code ignored = {};
        const std::filesystem::path candidate(path);
        return std::filesystem::is_directory(candidate, ignored) ? candidate : std::filesystem::path();
    }

    bool is_case_filter(std::string_view argument) {
        if (!argument.starts_with('-')) {
            return false;
        }
        while (argument.starts_with('-')) {
            argument.remove_prefix(1);
        }
        if (argument.starts_with("dt-")) {
            argument.remove_prefix(3);
        }
        return argument.starts_with("test-case=") || argument.starts_with("tc=");
    }

    bool is_listing_argument(std::string_view argument) {
        // doctest's query modes print machine-readable lists; nothing at all is printed then, not
        // even the banner on stderr. doctest accepts every option with or without its "dt-" prefix
        // (--dt-list-test-cases, -dt-ltc), so the prefix is dropped before matching.
        std::string normalized(argument);
        if (normalized.starts_with("--dt-")) {
            normalized.erase(2, 3);
        } else if (normalized.starts_with("-dt-")) {
            normalized.erase(1, 3);
        }

        const std::string_view option(normalized);
        return option.starts_with("--list-test-cases") || option.starts_with("-ltc")
          || option.starts_with("--list-test-suites") || option.starts_with("-lts")
          || option.starts_with("--list-reporters") || option.starts_with("-lr") || option.starts_with("--count")
          || option == "-c" || option.starts_with("--version") || option == "-v" || option.starts_with("--help")
          || option == "-h" || option == "-?";
    }

    // Pre-grows doctest's thread_local INFO context stack (a std::vector that keeps its storage once
    // grown) so the first INFO / CAPTURE / CHECK_MESSAGE of a case does not show up as a live
    // allocation in a memory_guard. Nested scopes are needed because capacity follows the deepest
    // simultaneous nesting, not the number of calls; see memory_guard.h for the remaining limits.
    constexpr u32 INFO_STACK_WARM_DEPTH = 16;

    void warm_info_stack(u32 depth) {
        if (depth == 0) {
            return;
        }
        INFO("test_main warm-up");
        warm_info_stack(depth - 1);
    }

    struct parsed_arguments {
        test_environment environment = {};
        std::vector<char *> doctestArguments = {};
        const char *caseFilter = nullptr;
        bool listing = false;
        bool valid = true;
    };

    bool apply_conjure_argument(std::string_view argument, test_environment &environment) {
        if (argument == "--conjure-isolated") {
            environment.isolatedProcess = true;
            return true;
        }
        if (argument == "--conjure-update-golden") {
            environment.updateGoldens = true;
            return true;
        }
        if (argument == "--conjure-continue-on-assert") {
            environment.continueOnAssert = true;
            return true;
        }
        if (argument.starts_with("--conjure-threads=")) {
            const std::optional<u64> value = parse_u64(argument.substr(std::string_view("--conjure-threads=").size()));
            if (!value.has_value() || *value > 1024) {
                std::fprintf(stderr, "%s: invalid thread count in '%.*s'\n", CONJURE_TEST_EXECUTABLE_NAME,
                  static_cast<int>(argument.size()), argument.data());
                return false;
            }
            environment.jobThreadCount = static_cast<u32>(*value);
            return true;
        }
        if (argument.starts_with("--conjure-seed=")) {
            const std::optional<u64> value = parse_u64(argument.substr(std::string_view("--conjure-seed=").size()));
            if (!value.has_value()) {
                std::fprintf(stderr, "%s: invalid seed in '%.*s'\n", CONJURE_TEST_EXECUTABLE_NAME,
                  static_cast<int>(argument.size()), argument.data());
                return false;
            }
            environment.seed = *value;
            return true;
        }

        std::fprintf(stderr, "%s: unknown option '%.*s' (known: --conjure-isolated, --conjure-update-golden, "
          "--conjure-continue-on-assert, --conjure-threads=N, --conjure-seed=N)\n", CONJURE_TEST_EXECUTABLE_NAME,
          static_cast<int>(argument.size()), argument.data());
        return false;
    }

    parsed_arguments parse_arguments(int argc, char **argv) {
        parsed_arguments parsed = {};
        test_environment &environment = parsed.environment;

        // Compile-time facts and environment variables first; arguments override them.
        environment.executableName = CONJURE_TEST_EXECUTABLE_NAME;
        environment.repoAssetRoot = std::filesystem::path(CONJURE_TEST_REPO_ASSET_ROOT);
        environment.downloadedAssetRoot = existing_directory_or_empty(CONJURE_TEST_DOWNLOADED_ASSET_ROOT);
        environment.outputRoot = std::filesystem::path(CONJURE_TEST_OUTPUT_ROOT);
        environment.temporaryRoot = std::filesystem::path(CONJURE_TEST_TEMP_ROOT);
        environment.goldenEnabled = CONJURE_TEST_GOLDEN_IMAGES != 0;
        environment.jobThreadCount = default_thread_count();
        environment.realWindowAllowed = environment_flag("CONJURE_TEST_WINDOW");
        environment.isolatedProcess = environment_flag("CONJURE_TEST_ISOLATED");
        environment.updateGoldens = environment_flag("CONJURE_TEST_UPDATE_GOLDEN");
        environment.continueOnAssert = environment_flag("CONJURE_TEST_CONTINUE_ON_ASSERT");

        // The one variable that overrides a compile definition (test_environment.h): it lets the
        // downloaded-assets precondition be exercised against a scratch directory.
        if (const std::optional<std::string> root = environment_variable("CONJURE_TEST_DOWNLOADED_ASSET_ROOT")) {
            environment.downloadedAssetRoot = existing_directory_or_empty(root->c_str());
        }

        if (const std::optional<std::string> seed = environment_variable("CONJURE_TEST_SEED")) {
            if (const std::optional<u64> value = parse_u64(*seed)) {
                environment.seed = *value;
            } else {
                std::fprintf(stderr, "%s: ignoring invalid CONJURE_TEST_SEED '%s'\n", CONJURE_TEST_EXECUTABLE_NAME,
                  seed->c_str());
            }
        }
        if (const std::optional<std::string> threads = environment_variable("CONJURE_TEST_THREADS")) {
            const std::optional<u64> value = parse_u64(*threads);
            if (value.has_value() && *value <= 1024) {
                environment.jobThreadCount = static_cast<u32>(*value);
            } else {
                std::fprintf(stderr, "%s: ignoring invalid CONJURE_TEST_THREADS '%s'\n", CONJURE_TEST_EXECUTABLE_NAME,
                  threads->c_str());
            }
        }

        parsed.doctestArguments.reserve(static_cast<usize>(argc) + 1);
        parsed.doctestArguments.push_back(argv[0]);
        for (int index = 1; index < argc; ++index) {
            const std::string_view argument(argv[index]);
            if (argument.starts_with("--conjure-")) {
                parsed.valid = apply_conjure_argument(argument, environment) && parsed.valid;
                continue;
            }
            if (is_listing_argument(argument)) {
                parsed.listing = true;
            }
            if (is_case_filter(argument)) {
                parsed.caseFilter = argv[index];
            }
            parsed.doctestArguments.push_back(argv[index]);
        }
        return parsed;
    }

#if defined(CONJURE_TEST_DOTNET_LAST)
    // Only split a whole console run. A positive case filter would combine with the second filter by OR,
    // first/last would select two shards, and a reporter or output file may require a single document.
    bool whole_console_run(const parsed_arguments &parsed) {
        if (parsed.listing || parsed.environment.isolatedProcess || parsed.caseFilter != nullptr) {
            return false;
        }
        for (usize index = 1; index < parsed.doctestArguments.size(); ++index) {
            std::string_view option(parsed.doctestArguments[index]);
            while (option.starts_with('-')) {
                option.remove_prefix(1);
            }
            if (option.starts_with("dt-")) {
                option.remove_prefix(3);
            }
            if (option.starts_with("first=") || option.starts_with("f=") || option.starts_with("last=")
              || option.starts_with("l=") || option.starts_with("reporters=") || option.starts_with("r=")
              || option.starts_with("out=") || option.starts_with("o=") || option.starts_with("abort-after=")
              || option.starts_with("aa=")) {
                return false;
            }
        }
        return true;
    }
#endif

    int run_tests(const parsed_arguments &parsed) {
        const int count = static_cast<int>(parsed.doctestArguments.size());
        doctest::Context context(count, parsed.doctestArguments.data());
        warm_info_stack(INFO_STACK_WARM_DEPTH);
#if defined(CONJURE_TEST_DOTNET_LAST)
        if (!context.shouldExit() && whole_console_run(parsed)) {
            // The CLR stays loaded until process exit. Apply the requested ordering within each group.
            // Run the second group even on failure and preserve failures from either one.
            std::fputs("Running native cases first, then [dotnet] cases in this process.\n", stderr);
            context.addFilter("test-case-exclude", "*[dotnet]*");
            const int nativeResult = context.run();
            const bool nativeFailed = sLastRunFailed;
            doctest::Context managed(count, parsed.doctestArguments.data());
            managed.addFilter("test-case", "*[dotnet]*");
            const int managedResult = managed.run();
            const bool managedFailed = sLastRunFailed;
            std::fprintf(
              stderr,
              "Native %s | [dotnet] %s | Overall %s\n",
              nativeFailed ? "FAIL" : "PASS",
              managedFailed ? "FAIL" : "PASS",
              nativeFailed || managedFailed ? "FAIL" : "PASS"
            );
            return nativeResult != 0 ? nativeResult : managedResult;
        }
#endif
        return context.run();
    }
}


/*===========================================================================*/
/*===========================================================================*/
// Entry point

int main(int argc, char **argv) {
    parsed_arguments parsed = parse_arguments(argc, argv);
    if (!parsed.valid) {
        return 3;
    }
    detail::set_environment(parsed.environment);

    // Quiet console: the ring buffer is the only sink; the listener prints it on failure.
    core::log::set_console_enabled(false);
    detail::install_global_log_ring(LOG_RING_CAPACITY);

    core::set_assert_handler(&detail::testing_assert_handler);

    core::random::seed(parsed.environment.seed);
    core::jobs::set_main_thread();

    // Diagnostics go to stderr: stdout carries the reporter's document (console, xml or junit).
    if (!parsed.listing) {
        std::fprintf(stderr, "seed=%llu threads=%u\n", static_cast<unsigned long long>(parsed.environment.seed),
          parsed.environment.jobThreadCount);
        std::fflush(stderr);
    }

    const int result = run_tests(parsed);

    core::log::flush();
    if (parsed.caseFilter != nullptr && sNoMatchingCases) {
        std::fprintf(stderr, "%s: no test cases matched %s\n", CONJURE_TEST_EXECUTABLE_NAME, parsed.caseFilter);
        return 3;
    }
    return result;
}
