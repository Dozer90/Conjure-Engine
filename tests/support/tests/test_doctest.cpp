#include "conjure/testing/doctest.h"

#include "support_child_runner.h"

#include "conjure/core/error.h"
#include "conjure/core/process.h"
#include "conjure/core/result.h"

#include <initializer_list>
#include <string>
#include <string_view>
#include <type_traits>

using namespace conjure;
using namespace conjure::core;
using namespace conjure::testing;

namespace {
    result<int> parse_positive(int value, int &evaluations) {
        ++evaluations;
        if (value <= 0) {
            return make_error(error_code::INVALID_ARGUMENT, "{} is not positive", value);
        }
        return value;
    }

    status succeed() {
        return status::success();
    }

    [[deprecated("pinned by the deprecated-call marker case")]] [[nodiscard]] int former_answer() noexcept {
        return 42;
    }
}

// Probes for declares_own_make_error: one enumeration with a factory of its own beside it and one without.
// The factory is only declared: the concept looks it up and never calls it.
namespace factory_probe {
    enum class bare_error : u16 {
        NONE = 0
    };

    enum class own_error : u16 {
        NONE = 0
    };

    [[nodiscard]] error make_error(own_error code, std::string_view detail);
}

namespace another_probe {
    enum class unrelated_error : u16 {
        NONE = 0
    };

    // A make_error beside one enumeration is not found for an enumeration of another namespace.
    [[nodiscard]] error make_error(factory_probe::bare_error code, std::string_view detail);
}

TEST_SUITE("testing/doctest") {

    TEST_CASE("regression - #400 an unreachable subcase fails once and leaves the next case runnable") {
        const process_result run =
          run_support_child({"-tc=support_child - stalled plan*", "--order-by=file", "--no-colors"}, {}, 10.0);
        REQUIRE_FALSE(run.timedOut);
        CHECK(run.exitCode == 1);
        CHECK(output_contains(run.standardOutput, "test cases: 2 | 1 passed | 1 failed"));
        // Two successful setup passes, then the same unmet REQUIRE twice.
        CHECK(output_contains(run.standardOutput, "assertions: 4 | 2 passed | 2 failed"));
        constexpr std::string_view REASON = "support_child - stalled plan between groups: repeated the same subcase";
        const usize at = run.standardError.find(REASON);
        REQUIRE(at != std::string::npos);
        CHECK(run.standardError.find(REASON, at + 1) == std::string::npos);
        CHECK(output_contains(run.standardError, "Nest them."));
        CHECK_FALSE(output_contains(run.standardOutput, "reached an unprepared check"));
        CHECK(output_contains(run.standardOutput, "ran the next case"));
    }

    TEST_CASE("regression - #400 distinct three-level subcases all run even when two leaves fail") {
        const process_result run = run_support_child({"-tc=support_child - three nested levels"});
        CHECK(run.exitCode == 0);
        CHECK_FALSE(output_contains(run.standardError, "repeated the same subcase"));
        for (const char *leaf : {"one", "two", "three", "four", "five", "six"}) {
            CAPTURE(leaf);
            const std::string marker = std::string("visited leaf ") + leaf;
            const usize at = run.standardOutput.find(marker);
            REQUIRE(at != std::string::npos);
            CHECK(run.standardOutput.find(marker, at + 1) == std::string::npos);
        }
    }

    TEST_CASE("describe_error - ok for values and the error text otherwise") {
        int evaluations = 0;

        CHECK(describe_error(parse_positive(3, evaluations)) == "ok");
        CHECK(describe_error(parse_positive(-1, evaluations)) == "core.INVALID_ARGUMENT: -1 is not positive");
        CHECK(describe_error(succeed()) == "ok");
    }

    TEST_CASE("has_error - matches one specific code") {
        int evaluations = 0;
        const result<int> failed = parse_positive(0, evaluations);

        CHECK(has_error(failed, error_code::INVALID_ARGUMENT));
        CHECK_FALSE(has_error(failed, error_code::NOT_FOUND));
        CHECK_FALSE(has_error(parse_positive(1, evaluations), error_code::INVALID_ARGUMENT));
    }

    TEST_CASE("CONJURE_REQUIRE_OK and CONJURE_CHECK_OK - evaluate the expression once") {
        int evaluations = 0;

        CONJURE_REQUIRE_OK(parse_positive(5, evaluations));
        CHECK(evaluations == 1);

        CONJURE_CHECK_OK(parse_positive(6, evaluations));
        CHECK(evaluations == 2);

        CONJURE_CHECK_OK(succeed());
    }

    TEST_CASE("CONJURE_CHECK_ERROR - accepts the expected code and evaluates once") {
        int evaluations = 0;

        CONJURE_CHECK_ERROR(parse_positive(-4, evaluations), error_code::INVALID_ARGUMENT);

        CHECK(evaluations == 1);
    }

    TEST_CASE("CONJURE_REQUIRE_NOT_NULL - yields the pointee and evaluates the expression once") {
        int value = 7;
        int evaluations = 0;
        const auto pointTo = [&value, &evaluations]() -> int * {
            ++evaluations;
            return &value;
        };

        int &reached = CONJURE_REQUIRE_NOT_NULL(pointTo());
        CHECK(evaluations == 1);
        CHECK(&reached == &value);
        reached = 9;
        CHECK(value == 9);

        // The constness of the pointee is kept: a pointer to const yields a reference to const.
        const int *readOnly = &value;
        static_assert(std::is_same_v<decltype(CONJURE_REQUIRE_NOT_NULL(readOnly)), const int &>);
        CHECK(CONJURE_REQUIRE_NOT_NULL(readOnly) == 9);
    }

    TEST_CASE("CONJURE_REQUIRE_NOT_NULL - a null pointer fails at the caller's file and ends the case") {
        const process_result run = run_support_child(
          {"-tc=support_child - CONJURE_REQUIRE_NOT_NULL with a null pointer ends the case", "--conjure-isolated"}
        );

        CHECK(run.exitCode != 0);
        CHECK(run.exitCode != SKIP_EXIT_CODE);
        CHECK(output_contains(run.standardOutput, "REQUIRE_NOT_NULL( missing ) is null"));
        CHECK_FALSE(output_contains(run.standardOutput, "reached after the null pointer"));

        // The failure is logged at the call's line in support_child.cpp, which the child prints before the call. The
        // case's own start line is in the same file, so the file name alone would prove nothing. doctest writes the
        // location as file(line): under MSVC and as file:line: elsewhere (its gnu_file_line default).
        constexpr std::string_view CALL_LINE_PREFIX = "null call line ";
        const usize prefixAt = run.standardOutput.find(CALL_LINE_PREFIX);
        REQUIRE(prefixAt != std::string::npos);
        const usize numberAt = prefixAt + CALL_LINE_PREFIX.size();
        const std::string callLine =
          run.standardOutput.substr(numberAt, run.standardOutput.find_first_not_of("0123456789", numberAt) - numberAt);
        REQUIRE_FALSE(callLine.empty());
        CAPTURE(callLine);
        const bool atCaller = output_contains(run.standardOutput, "support_child.cpp(" + callLine + ")")
                              || output_contains(run.standardOutput, "support_child.cpp:" + callLine + ":");
        CHECK(atCaller);
        CHECK_FALSE(output_contains(run.standardOutput, "doctest.h("));
        CHECK_FALSE(output_contains(run.standardOutput, "doctest.h:"));

        // Ended as a failed REQUIRE ends a case: no unexpected exception reported, and exactly one assertion, the
        // failed one, on the summary's assertions line (every count there is one digit wide).
        CHECK_FALSE(output_contains(run.standardOutput, "THREW exception"));
        const usize assertionsAt = run.standardOutput.find("[doctest] assertions:");
        REQUIRE(assertionsAt != std::string::npos);
        const std::string assertionsLine =
          run.standardOutput.substr(assertionsAt, run.standardOutput.find('\n', assertionsAt) - assertionsAt);
        CAPTURE(assertionsLine);
        CHECK(output_contains(assertionsLine, "assertions: 1 | 0 passed | 1 failed |"));
    }

    TEST_CASE("CONJURE_TEST_DEPRECATED_BEGIN - a deprecated call between the markers builds as a warning-free call") {
        CONJURE_TEST_DEPRECATED_BEGIN
        const int answer = former_answer();
        CONJURE_TEST_DEPRECATED_END

        CHECK(answer == 42);
    }

    TEST_CASE("StringMaker - prints errors and codes") {
        const error failure(error_code::NOT_FOUND, "missing.txt");

        CHECK(std::string(doctest::toString(failure).c_str()) == "core.NOT_FOUND: missing.txt");
        CHECK(std::string(doctest::toString(error_code::TIMEOUT).c_str()) == "TIMEOUT");
    }

    TEST_CASE("declares_own_make_error - finds a make_error declared beside the enumeration and nothing else") {
        CHECK(declares_own_make_error<factory_probe::own_error>);
        CHECK(declares_own_make_error<error_code>);

        // core::make_error is visible here through the using-directive, yet the concept sees only what
        // argument-dependent lookup finds from the enumeration's own namespace.
        CHECK_FALSE(declares_own_make_error<factory_probe::bare_error>);
        CHECK_FALSE(declares_own_make_error<another_probe::unrelated_error>);
        CHECK_FALSE(declares_own_make_error<int>);
    }

    TEST_CASE("environment - is reachable from every test") {
        CHECK_FALSE(environment().executableName.empty());
    }
}
