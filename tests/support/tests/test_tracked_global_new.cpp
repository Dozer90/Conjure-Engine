#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/memory_guard.h"

#include "conjure/core/platform_detect.h"
#include "conjure/core/types.h"

#include <atomic>
#include <thread>
#include <vector>

#if CONJURE_PLATFORM_WINDOWS
    #include <Windows.h>
#endif

#if CONJURE_PLATFORM_LINUX
    #include <dlfcn.h>

    #include <cstdint>
    #include <memory>
    #include <new>
    #include <string>
#endif

// Self-tests of the global operator new/delete replacement every test executable is built with
// (tests/support/src/tracked_global_new.cpp): which allocations of a thread the gates count. The
// threads are raw on purpose: the C runtime's thread_local set-up runs on every thread the process
// starts, including operating-system threads no job system owns, and that is what is under test.

using namespace conjure;
using namespace conjure::testing;

namespace {
    // Constructed by the C runtime on every thread (on Windows inside the thread's TLS set-up, on POSIX
    // on first use) and grown only by the code of the thread under test.
    thread_local std::vector<int> sGrownByThread = {};

    // Where make_and_drop_vector() last put its elements. Publishing the address makes the allocation observable:
    // an optimiser may remove a new/delete pair whose memory never escapes (allowed since C++14), and GCC at -O2
    // removed this one, so the counts it is the reference for were zero in an optimised build.
    std::atomic<const int *> sLastVectorData = nullptr;

    usize make_and_drop_vector() {
        const std::vector<int> values(64);
        sLastVectorData.store(values.data(), std::memory_order_relaxed);
        return values.size();
    }

#if CONJURE_PLATFORM_WINDOWS
    // Generous: the threads below do nothing but start, wait for an event and return.
    constexpr DWORD THREAD_WAIT_MILLISECONDS = 60'000;

    DWORD WINAPI return_at_once(LPVOID) {
        return 0;
    }

    struct parked_thread_events {
        HANDLE started = nullptr;
        HANDLE release = nullptr;
    };

    DWORD WINAPI signal_and_wait(LPVOID parameter) {
        const parked_thread_events *events = static_cast<const parked_thread_events *>(parameter);
        SetEvent(events->started);
        WaitForSingleObject(events->release, THREAD_WAIT_MILLISECONDS);
        return 0;
    }
#endif

#if CONJURE_PLATFORM_LINUX
    using library_thread_run = int (*)(void (*)(void *), void *);

    /// <summary>
    /// conjure_foreign_thread_run of a build of foreign_thread.cpp: CONJURE_SUPPORT_FOREIGN_THREAD_PATH,
    /// built outside the executables' directory (code from outside the build), or
    /// CONJURE_SUPPORT_BUILD_THREAD_PATH, built in a folder below it (the build's own). The library stays
    /// loaded for the rest of the process.
    /// </summary>
    library_thread_run load_library_thread_run(const char *path) {
        void *library = dlopen(path, RTLD_NOW | RTLD_LOCAL);
        if (library == nullptr) {
            const char *error = dlerror();
            const std::string text = error == nullptr ? std::string("no error text") : std::string(error);
            FAIL("dlopen failed: " << text);
        }
        void *symbol = dlsym(library, "conjure_foreign_thread_run");
        REQUIRE(symbol != nullptr);
        return reinterpret_cast<library_thread_run>(symbol);
    }

    /// <summary>
    /// Runs 'work' on a thread the loaded library starts, and requires that it ran.
    /// </summary>
    template <typename Work>
    void run_on_library_thread(library_thread_run run, Work &work) {
        const auto trampoline = [](void *argument) {
            (*static_cast<Work *>(argument))();
        };
        REQUIRE(run(trampoline, &work) == 0);
    }
#endif
}

TEST_SUITE("testing/tracked_global_new") {

#if CONJURE_PLATFORM_WINDOWS

    /*-----------------------------------------------------------------------*/
    // The C runtime's thread_local set-up and teardown (Windows)

    TEST_CASE("operator new - a bare operating-system thread counts no allocation inside a gate") {
        allocation_scope scope = {};

        const HANDLE thread = CreateThread(nullptr, 0, &return_at_once, nullptr, 0, nullptr);
        const bool created = thread != nullptr;
        DWORD waited = WAIT_FAILED;
        if (created) {
            waited = WaitForSingleObject(thread, THREAD_WAIT_MILLISECONDS);
            CloseHandle(thread);
        }

        // Read before any CHECK: doctest's message machinery allocates.
        const u64 allocations = scope.allocation_count();
        const u64 frees = scope.free_count();
        REQUIRE(created);
        REQUIRE(waited == WAIT_OBJECT_0);
        CHECK(allocations == 0);
        CHECK(frees == 0);
    }

    TEST_CASE("operator new - a bare operating-system thread leaves no live allocation while it runs or after") {
        parked_thread_events events = {};
        events.started = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        events.release = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        REQUIRE(events.started != nullptr);
        REQUIRE(events.release != nullptr);

        memory_guard guard = {};
        const HANDLE thread = CreateThread(nullptr, 0, &signal_and_wait, &events, 0, nullptr);
        const bool created = thread != nullptr;
        DWORD started = WAIT_FAILED;
        DWORD exited = WAIT_FAILED;
        i64 whileRunning = -1;
        i64 afterExit = -1;
        if (created) {
            started = WaitForSingleObject(events.started, THREAD_WAIT_MILLISECONDS);
            whileRunning = guard.live_delta();
            SetEvent(events.release);
            exited = WaitForSingleObject(thread, THREAD_WAIT_MILLISECONDS);
            afterExit = guard.live_delta();
            CloseHandle(thread);
        }
        CloseHandle(events.started);
        CloseHandle(events.release);

        REQUIRE(created);
        REQUIRE(started == WAIT_OBJECT_0);
        REQUIRE(exited == WAIT_OBJECT_0);
        CHECK(whileRunning == 0);
        CHECK(afterExit == 0);
    }

#endif

    /*-----------------------------------------------------------------------*/
    // What a thread's own code does stays counted (every platform)

    TEST_CASE("operator new - allocations a thread's own code makes are counted") {
        // The same work on the test thread gives the expected counts: a Debug MSVC std::vector also
        // allocates an iterator-debugging proxy.
        allocation_scope reference = {};
        const usize referenceSize = make_and_drop_vector();
        const u64 expectedAllocations = reference.allocation_count();
        const u64 expectedFrees = reference.free_count();

        u64 allocations = 0;
        u64 frees = 0;
        usize size = 0;
        std::thread worker([&allocations, &frees, &size] {
            allocation_scope scope = {};
            size = make_and_drop_vector();
            allocations = scope.allocation_count();
            frees = scope.free_count();
        });
        worker.join();

        CHECK(referenceSize == 64);
        CHECK(size == 64);
        CHECK(expectedAllocations >= 1);
        CHECK(allocations == expectedAllocations);
        CHECK(frees == expectedFrees);
    }

    TEST_CASE("operator new - a thread_local the thread grew and released at its exit leaves no live allocation") {
        memory_guard guard = {};

        std::thread worker([] {
            sGrownByThread.resize(256);
        });
        worker.join();

        const i64 afterExit = guard.live_delta();
        CHECK(afterExit == 0);
    }

#if CONJURE_PLATFORM_LINUX

    /*-----------------------------------------------------------------------*/
    // Threads started by code from outside the build (Linux, #262)

    TEST_CASE("regression - #262 a thread a library from outside the build started counts no allocation") {
        const library_thread_run run = load_library_thread_run(CONJURE_SUPPORT_FOREIGN_THREAD_PATH);
        u64 allocations = 1;
        u64 frees = 1;
        usize size = 0;
        auto work = [&allocations, &frees, &size] {
            allocation_scope scope = {};
            size = make_and_drop_vector();
            allocations = scope.allocation_count();
            frees = scope.free_count();
        };

        memory_guard guard = {};
        run_on_library_thread(run, work);
        CHECK(size == 64);
        CHECK(allocations == 0);
        CHECK(frees == 0);
        CHECK(guard.live_delta() == 0);
    }

    TEST_CASE("operator new - a thread a library in the build's directory started is counted") {
        const library_thread_run run = load_library_thread_run(CONJURE_SUPPORT_BUILD_THREAD_PATH);
        allocation_scope reference = {};
        const usize referenceSize = make_and_drop_vector();
        const u64 expectedAllocations = reference.allocation_count();

        u64 allocations = 0;
        usize size = 0;
        auto work = [&allocations, &size] {
            allocation_scope scope = {};
            size = make_and_drop_vector();
            allocations = scope.allocation_count();
        };
        run_on_library_thread(run, work);
        CHECK(referenceSize == 64);
        CHECK(size == 64);
        CHECK(expectedAllocations >= 1);
        CHECK(allocations == expectedAllocations);
    }

    TEST_CASE("operator new - a foreign thread's block is not counted when the test thread frees it") {
        const library_thread_run run = load_library_thread_run(CONJURE_SUPPORT_FOREIGN_THREAD_PATH);
        std::unique_ptr<int[]> values = nullptr;
        auto work = [&values] {
            values = std::make_unique<int[]>(16);
        };
        run_on_library_thread(run, work);
        REQUIRE(values != nullptr);

        allocation_scope scope = {};
        memory_guard guard = {};
        values.reset();
        CHECK(scope.free_count() == 0);
        CHECK(guard.live_delta() == 0);
    }

    TEST_CASE("operator new - a block the test thread allocated is counted when a foreign thread frees it") {
        const library_thread_run run = load_library_thread_run(CONJURE_SUPPORT_FOREIGN_THREAD_PATH);
        memory_guard guard = {};
        std::unique_ptr<int[]> values = std::make_unique<int[]>(16);
        CHECK(guard.live_delta() == 1);

        auto work = [&values] {
            values.reset();
        };
        run_on_library_thread(run, work);
        CHECK(values == nullptr);
        CHECK(guard.live_delta() == 0);
    }

    // The two limits of classifying by thread (tracked_global_new.cpp, "Limit:"): a block reallocated on
    // the other kind of thread than the one that allocated it moves a gate by one. Pinned so a change to
    // the rule shows here.

    TEST_CASE("operator new - a test-thread vector a foreign thread grows reads as one free too many") {
        const library_thread_run run = load_library_thread_run(CONJURE_SUPPORT_FOREIGN_THREAD_PATH);
        std::vector<int> values = {};
        values.reserve(4);

        memory_guard guard = {};
        auto work = [&values] {
            values.reserve(64);
        };
        run_on_library_thread(run, work);
        CHECK(values.capacity() >= 64);
        CHECK(guard.live_delta() == -1);
        guard.reset_baseline();
        values = std::vector<int>();
    }

    TEST_CASE("operator new - a foreign-thread vector the test thread grows reads as one leak") {
        const library_thread_run run = load_library_thread_run(CONJURE_SUPPORT_FOREIGN_THREAD_PATH);
        std::vector<int> values = {};
        auto work = [&values] {
            values.reserve(4);
        };
        run_on_library_thread(run, work);

        memory_guard guard = {};
        values.reserve(64);
        CHECK(values.capacity() >= 64);
        CHECK(guard.live_delta() == 1);
        values = std::vector<int>();
        CHECK(guard.live_delta() == 0);
    }

    TEST_CASE("operator new - an over-aligned block keeps its alignment and its count, on either kind of thread") {
        constexpr std::size_t ALIGNMENT = 256;
        const library_thread_run run = load_library_thread_run(CONJURE_SUPPORT_FOREIGN_THREAD_PATH);

        allocation_scope scope = {};
        void *counted = ::operator new(40, std::align_val_t{ALIGNMENT});
        CHECK(reinterpret_cast<std::uintptr_t>(counted) % ALIGNMENT == 0);
        CHECK(scope.allocation_count() == 1);
        CHECK(scope.allocated_bytes() == 40);

        void *uncounted = nullptr;
        auto work = [&uncounted] {
            uncounted = ::operator new(40, std::align_val_t{ALIGNMENT});
        };
        run_on_library_thread(run, work);
        CHECK(reinterpret_cast<std::uintptr_t>(uncounted) % ALIGNMENT == 0);
        CHECK(scope.allocation_count() == 1);

        ::operator delete(uncounted, std::align_val_t{ALIGNMENT});
        ::operator delete(counted, 40, std::align_val_t{ALIGNMENT});
        CHECK(scope.free_count() == 1);
    }

#endif
}
