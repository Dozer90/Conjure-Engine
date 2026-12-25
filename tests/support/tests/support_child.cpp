// Cases run by conjure_support_tests in a child process (see tests/support/tests/CMakeLists.txt).
// Each is selected with -tc="<name>" and observed through its exit code and output; several fail on
// purpose, which is why this program is not registered with CTest. Direct writes to stdout are
// deliberate here: the parent reads them to see how far a case got.

#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/assert_capture.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/memory_guard.h"
#include "conjure/testing/test_environment.h"

#include "conjure/core/assert.h"
#include "conjure/core/error.h"
#include "conjure/core/log.h"
#include "conjure/core/result.h"

#include <cstdio>
#include <initializer_list>
#include <memory>
#include <string_view>
#include <vector>

#if defined(CONJURE_SUPPORT_RUNTIME_PATH)
    #include <dlfcn.h>
#endif

using namespace conjure;
using namespace conjure::testing;

namespace {
#if defined(CONJURE_SUPPORT_RUNTIME_PATH)
    // Runtime work straddles the baseline. A real engine allocation inside a callback must still
    // count, even on a thread the runtime starts. Keep the fake runtime loaded like CoreCLR.
    void check_runtime_blocks(bool leak) {
        using callback = void (*)(void *);
        using allocate = void (*)(std::unique_ptr<int[]> *, callback, void *);
        using run = int (*)(callback, void *);
        void *library = dlopen(CONJURE_SUPPORT_RUNTIME_PATH, RTLD_NOW | RTLD_LOCAL);
        REQUIRE(library != nullptr);
        const auto start = reinterpret_cast<allocate>(dlsym(library, "conjure_runtime_allocate"));
        const auto worker = reinterpret_cast<run>(dlsym(library, "conjure_foreign_thread_run"));
        REQUIRE(start != nullptr);
        REQUIRE(worker != nullptr);
        void *other = dlopen(CONJURE_SUPPORT_BUILD_THREAD_PATH, RTLD_NOW | RTLD_LOCAL);
        REQUIRE(other != nullptr);
        const auto ordinary = reinterpret_cast<allocate>(dlsym(other, "conjure_runtime_allocate"));
        REQUIRE(ordinary != nullptr);

        struct blocks {
            std::unique_ptr<int[]> runtime = nullptr;
            std::unique_ptr<int[]> engine = nullptr;
        };
        blocks held = {};
        const auto acquire = [](void *argument) {
            static_cast<blocks *>(argument)->engine = std::make_unique<int[]>(16);
        };
        // An identical call from another shared library must count both blocks.
        {
            blocks reference = {};
            allocation_scope counted = {};
            ordinary(&reference.runtime, acquire, &reference);
            CHECK(counted.allocation_count() == 2);
        }
        allocation_scope scope = {};
        start(&held.runtime, acquire, &held);
        const u64 allocations = scope.allocation_count();
        REQUIRE(held.runtime != nullptr);
        REQUIRE(held.engine != nullptr);
        CHECK(allocations == 1);
        held.engine.reset();

        memory_guard guard = {};
        const auto release = [](void *argument) {
            static_cast<blocks *>(argument)->runtime.reset();
        };
        REQUIRE(worker(release, &held) == 0);
        CHECK(held.runtime == nullptr);
        CHECK(guard.live_delta() == 0);
        if (leak) {
            REQUIRE(worker(acquire, &held) == 0);
            REQUIRE(held.engine != nullptr);
            // This block outlives the guard. Its destructor runs after the expected failure.
        }
    }
#endif

    core::result<int> positive(int value) {
        if (value <= 0) {
            return core::make_error(core::error_code::INVALID_ARGUMENT, "{} is not positive", value);
        }
        return value;
    }
}

TEST_SUITE("testing/support_child") {

    /*-----------------------------------------------------------------------*/
    // Preconditions and environment

    TEST_CASE("support_child - unmet precondition") {
        CONJURE_TEST_REQUIRE(precondition::REAL_WINDOW);
        FAIL("REAL_WINDOW must not hold when CONJURE_TEST_WINDOW is unset");
    }

    TEST_CASE("support_child - met precondition runs the case") {
        CONJURE_TEST_REQUIRE(precondition::REAL_WINDOW);
        CHECK(environment().realWindowAllowed);
    }

    TEST_CASE("support_child - downloaded assets precondition") {
        CONJURE_TEST_REQUIRE(precondition::DOWNLOADED_ASSETS);
        CHECK(precondition_holds(precondition::DOWNLOADED_ASSETS));
        CHECK_FALSE(environment().downloadedAssetRoot.empty());
    }

    TEST_CASE("support_child - environment reflects the arguments") {
        CHECK(environment().seed == 0x1234);
        CHECK(environment().jobThreadCount == 3);
        CHECK_FALSE(environment().isolatedProcess);
    }

    /*-----------------------------------------------------------------------*/
    // memory_guard

#if defined(CONJURE_SUPPORT_RUNTIME_PATH)
    TEST_CASE("support_child - release an earlier runtime block") {
        check_runtime_blocks(false);
    }

    TEST_CASE("support_child - leak one block in a runtime callback") {
        check_runtime_blocks(true);
    }
#endif

    TEST_CASE("support_child - leaked allocation fails the memory guard") {
        // Destroyed after the guard so the guard's destructor sees the live block; then freed.
        std::unique_ptr<int> leaked = nullptr;
        memory_guard guard = {};
        leaked = std::make_unique<int>(42);
        CHECK(*leaked == 42);
    }

    TEST_CASE("support_child - clean memory guard passes") {
        memory_guard guard = {};
        {
            std::vector<int> values = {};
            values.resize(1000);
            CHECK(values.size() == 1000);
        }
    }

    TEST_CASE("support_child - memory guard tolerates doctest message macros") {
        memory_guard guard = {};

        CHECK_MESSAGE(1 + 1 == 2, "arithmetic still works");
        {
            INFO("an INFO scope");
            CHECK(true);
        }
        CONJURE_REQUIRE_OK(positive(1));
        CONJURE_CHECK_OK(positive(2));
        CONJURE_CHECK_ERROR(positive(0), core::error_code::INVALID_ARGUMENT);
        for (int index = 0; index < 3; ++index) {
            CAPTURE(index);
            CHECK(index >= 0);
        }
        int sum = 0;
        CONJURE_CHECK_NO_ALLOCATIONS(sum = 1 + 2);
        CHECK(sum == 3);
    }

    TEST_CASE("support_child - memory guard around subcases") {
        // Encloses the SUBCASE boundaries: doctest's per-case bookkeeping is counted (memory_guard.h).
        memory_guard guard = {};
        int chosen = 0;
        SUBCASE("first") {
            chosen = 1;
        }
        SUBCASE("second") {
            chosen = 2;
        }
        CHECK(chosen != 0);
    }

    TEST_CASE("support_child - memory guard rebaselined after subcase selection") {
        memory_guard guard = {};
        int chosen = 0;
        SUBCASE("first") {
            chosen = 1;
        }
        SUBCASE("second") {
            chosen = 2;
        }
        guard.reset_baseline();

        std::vector<int> values(static_cast<usize>(chosen) * 16);
        CHECK(values.size() == static_cast<usize>(chosen) * 16);
        values.clear();
        values.shrink_to_fit();
    }

    TEST_CASE("support_child - memory guard created inside the subcase") {
        SUBCASE("first") {
            memory_guard guard = {};
            std::vector<int> values(16);
            CHECK(values.size() == 16);
            values.clear();
            values.shrink_to_fit();
        }
        SUBCASE("second") {
            memory_guard guard = {};
            std::vector<int> values(32);
            CHECK(values.size() == 32);
            values.clear();
            values.shrink_to_fit();
        }
    }

    /*-----------------------------------------------------------------------*/
    // log_capture

    TEST_CASE("support_child - unallowed error fails the log capture") {
        log_capture logs = {};
        CONJURE_LOG_ERROR(core::LOG_CORE, "deliberate error for the support self-test");
        CHECK(logs.count(core::log_level::ERR) == 1);
    }

    TEST_CASE("support_child - allowed error passes the log capture") {
        log_capture logs = {};
        logs.allow_errors();
        CONJURE_LOG_ERROR(core::LOG_CORE, "deliberate error for the support self-test");
        CHECK(logs.contains(core::log_level::ERR, "deliberate error"));
    }

    /*-----------------------------------------------------------------------*/
    // Asserts and allocation gates

    TEST_CASE("support_child - unexpected assert fails the case") {
        CONJURE_ASSERT(false, "deliberate assert for the support self-test");
        std::puts("reached after the assert");
        std::fflush(stdout);
        CHECK(true);
    }

    TEST_CASE("support_child - allocation inside CONJURE_CHECK_NO_ALLOCATIONS fails") {
        std::vector<int> values = {};
        CONJURE_CHECK_NO_ALLOCATIONS(values.resize(64));
        CHECK(values.size() == 64);
    }

    TEST_CASE("support_child - CONJURE_CHECK_ASSERTS with no assert fails") {
        int calls = 0;
        CONJURE_CHECK_ASSERTS(++calls);
        CHECK(calls == (CONJURE_ASSERTS_ENABLED ? 1 : 0));
    }

    TEST_CASE("support_child - CONJURE_CHECK_ASSERTS with two asserts fails") {
        int calls = 0;
        const auto violateTwice = [&calls] {
            ++calls;
            CONJURE_ASSERT(calls < 0, "first");
            CONJURE_ASSERT(calls < 0, "second");
        };
        CONJURE_CHECK_ASSERTS(violateTwice());
        CHECK(calls == (CONJURE_ASSERTS_ENABLED ? 1 : 0));
    }

    /*-----------------------------------------------------------------------*/
    // Pointer helper

    TEST_CASE("support_child - CONJURE_REQUIRE_NOT_NULL with a null pointer ends the case") {
        // The null is read through a volatile so the optimiser cannot prove it: a constant null would make the rest of
        // the case provably unreachable after the inlined helper (MSVC C4702, an error under /WX in Development).
        const int *volatile nullSource = nullptr;
        const int *missing = nullSource;
        // Prints the line of the CONJURE_REQUIRE_NOT_NULL call two lines down; the parent expects the failure reported
        // there, which proves it is logged at the caller's location and not inside the helper.
        std::printf("null call line %d\n", __LINE__ + 2);
        std::fflush(stdout);
        const int &value = CONJURE_REQUIRE_NOT_NULL(missing);
        std::puts("reached after the null pointer");
        std::fflush(stdout);
        CHECK(value == 0);
    }

    // Keep the old runner's unbounded diagnostics out of the pipe. Even a decorator expecting a failed
    // assertion must not turn an incomplete traversal into a successful case.
    TEST_CASE("support_child - stalled plan between groups" * doctest::no_output() * doctest::should_fail()) {
        bool prepared = false;
        SUBCASE("first setup") {
            prepared = true;
        }
        SUBCASE("second setup") {
            prepared = true;
        }
        REQUIRE(prepared);
        SUBCASE("first check") {
            std::puts("reached an unprepared check");
        }
        SUBCASE("second check") {
            std::puts("reached an unprepared check");
        }
    }

    TEST_CASE("support_child - stalled plan sentinel") {
        std::puts("ran the next case");
    }

    TEST_CASE("support_child - three nested levels" * doctest::expected_failures(2)) {
        SUBCASE("outer") {
            SUBCASE("middle") {
                for (const char *name : {"leaf one", "leaf two", "leaf three"}) {
                    SUBCASE(name) {
                        std::printf("visited %s\n", name);
                        CHECK(std::string_view(name) == "leaf one");
                    }
                }
                SUBCASE("same name") {
                    std::puts("visited leaf four");
                }
                SUBCASE("same name") {
                    std::puts("visited leaf five");
                }
                SUBCASE("last") {
                    std::puts("visited leaf six");
                }
            }
        }
    }

    TEST_CASE("support_child - passes") {
        CHECK(true);
    }
}
