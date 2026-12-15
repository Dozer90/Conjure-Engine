// A shared library whose threads the self-tests of tracked_global_new.cpp place (test_tracked_global_new.cpp,
// Linux only, #262). Built twice: outside the executables' directory it stands in for code from outside the
// build, such as a graphics driver, so a thread it starts is foreign and its allocations are not counted;
// in a folder below that directory it is the build's own, and they are. It allocates nothing itself; the
// work it runs is the test's.

#include "conjure/core/platform_detect.h"

#include <pthread.h>

namespace {
    struct foreign_work {
        void (*work)(void *) = nullptr;
        void *argument = nullptr;
    };

    void *run_work(void *parameter) {
        const foreign_work *work = static_cast<const foreign_work *>(parameter);
        work->work(work->argument);
        return nullptr;
    }
}

/// <summary>
/// Runs 'work' with 'argument' on a thread this library starts and returns once the thread has ended: 0, or
/// the error pthread_create or pthread_join gave.
/// </summary>
extern "C" CONJURE_SYMBOL_EXPORT int conjure_foreign_thread_run(
  void (*work)(void *),
  void *argument
) {
    foreign_work started = {.work = work, .argument = argument};
    pthread_t thread = {};
    const int created = pthread_create(&thread, nullptr, &run_work, &started);
    if (created != 0) {
        return created;
    }
    return pthread_join(thread, nullptr);
}
