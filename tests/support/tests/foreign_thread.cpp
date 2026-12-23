// A shared library whose threads the self-tests of tracked_global_new.cpp place (test_tracked_global_new.cpp,
// Linux only, #262). Built twice: outside the executables' directory it stands in for code from outside the
// build, such as a graphics driver, so a thread it starts is foreign and its allocations are not counted;
// in a folder below that directory it is the build's own, and they are. The child also uses the first build to
// model a runtime calling operator new[] itself on the test thread (#378).

#include "conjure/core/platform_detect.h"

#include <pthread.h>

#include <memory>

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

/// <summary>
/// Allocate in the library and call back into the executable on the same thread.
/// </summary>
extern "C" CONJURE_SYMBOL_EXPORT void conjure_runtime_allocate(
  std::unique_ptr<int[]> *storage,
  void (*callback)(void *),
  void *argument
) {
    // Keep the library on the stack even with sibling-call optimisation.
    callback(argument);
    *storage = std::make_unique<int[]>(16);
}
