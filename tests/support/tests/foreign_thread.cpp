// A shared library that stands in for code from outside the build, such as a graphics driver, in the
// self-tests of tracked_global_new.cpp (test_tracked_global_new.cpp, Linux only). It is built outside the
// executables' directory, so a thread it starts is foreign there: allocations on it are not counted (#262).
// It allocates nothing itself; the work it runs is the test's.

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
extern "C" __attribute__((visibility("default"))) int conjure_foreign_thread_run(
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
