#include "conjure/core/jobs/main_thread.h"

#include "conjure/core/assert.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <iterator>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::core;

/*===========================================================================*/
/*===========================================================================*/
// Process-wide state

namespace {
    struct main_thread_state {
        // Every is_main_thread() call reads the designation, on whatever thread asks. A cache line of padding on
        // each side keeps it apart from the queue's mutex, which each posting thread writes, and from whatever
        // is placed before this object.
        [[maybe_unused]] std::array<byte, CACHE_LINE_SIZE> designationLeadPadding = {};
        std::atomic<std::thread::id> mainThread = std::thread::id();
        [[maybe_unused]] std::array<byte, CACHE_LINE_SIZE> designationTailPadding = {};
        std::mutex queueMutex = {};
        std::vector<std::function<void()>> queue = {};   // guarded by queueMutex
    };

    // Function-local so the state is ready whatever the static initialisation order of the
    // translation units that post during start-up.
    main_thread_state &state() noexcept {
        static main_thread_state instance = {};
        return instance;
    }
}

/*===========================================================================*/
/*===========================================================================*/
// Main thread identity

bool conjure::core::jobs::is_main_thread() noexcept {
    const std::thread::id self = std::this_thread::get_id();
    std::atomic<std::thread::id> &mainThread = state().mainThread;

    // A load is all it takes once a main thread is designated, which is every call but a process's first.
    // Every native entry a script calls asks, and an exchange writes the cache line under a lock even when it
    // fails (code sweep L-perf-3).
    std::thread::id designated = mainThread.load(std::memory_order_acquire);
    if (designated == std::thread::id()) {
        // Nobody has claimed the main thread yet: the first thread to ask becomes it. A thread that loses the
        // exchange finds the winner's id in 'designated'.
        const bool claimed = mainThread.compare_exchange_strong(
          designated,
          self,
          std::memory_order_acq_rel,
          std::memory_order_acquire
        );
        if (claimed) {
            return true;
        }
    }
    return designated == self;
}

void conjure::core::jobs::set_main_thread() noexcept {
    state().mainThread.store(std::this_thread::get_id(), std::memory_order_release);
}

void conjure::core::jobs::reset_main_thread() noexcept {
    state().mainThread.store(std::thread::id(), std::memory_order_release);
}

std::thread::id conjure::core::jobs::main_thread_id() noexcept {
    return state().mainThread.load(std::memory_order_acquire);
}

/*===========================================================================*/
/*===========================================================================*/
// Task queue

void conjure::core::jobs::post_to_main_thread(std::function<void()> task) {
    CONJURE_ASSERT(task != nullptr, "post_to_main_thread: empty task");
    if (!task) {
        return;
    }

    main_thread_state &shared = state();
    const std::scoped_lock lock(shared.queueMutex);
    shared.queue.push_back(std::move(task));
}

usize conjure::core::jobs::drain_main_thread_queue() {
    // Compare against the designation instead of calling is_main_thread(): the drain must never
    // claim the main thread for a caller, and off the main thread the tasks have to stay queued
    // (they exist precisely because they may only run there).
    const bool onMainThread = main_thread_id() == std::this_thread::get_id();
    CONJURE_ASSERT(onMainThread, "drain_main_thread_queue called off the main thread");
    if (!onMainThread) {
        return 0;
    }

    // Swap the queue out so tasks posted while draining (including from the tasks themselves)
    // are left for the next drain and the lock is never held while user code runs.
    main_thread_state &shared = state();
    std::vector<std::function<void()>> tasks = {};
    {
        const std::scoped_lock lock(shared.queueMutex);
        tasks.swap(shared.queue);
    }

    for (std::function<void()> &task : tasks) {
        task();
    }
    const usize ran = tasks.size();

    // The callables are destroyed outside the lock. The emptied buffer goes back when nothing was posted
    // meanwhile, so a steady stream of posts reuses one allocation instead of growing a fresh queue
    // after every drain.
    tasks.clear();
    {
        const std::scoped_lock lock(shared.queueMutex);
        if (shared.queue.empty()) {
            shared.queue.swap(tasks);
        }
    }
    return ran;
}

usize conjure::core::jobs::clear_main_thread_queue() {
    // As in the drain: the tasks are the main thread's, and so is destroying what they hold.
    const bool onMainThread = main_thread_id() == std::this_thread::get_id();
    CONJURE_ASSERT(onMainThread, "clear_main_thread_queue called off the main thread");
    if (!onMainThread) {
        return 0;
    }

    // Each batch is taken under the lock and destroyed outside it: what a task holds may post to this queue, or
    // ask its size, from its destructor. A task posted that way would outlive the clear, so the loop goes on
    // until it finds the queue empty.
    main_thread_state &shared = state();
    usize dropped = 0;
    while (true) {
        std::vector<std::function<void()>> batch = {};
        {
            const std::scoped_lock lock(shared.queueMutex);
            batch.swap(shared.queue);
        }
        if (batch.empty()) {
            return dropped;
        }
        dropped += batch.size();
    }
}

usize conjure::core::jobs::discard_main_thread_tasks(
  const std::function<bool(const std::function<void()> &task)> &selects
) {
    const bool onMainThread = main_thread_id() == std::this_thread::get_id();
    CONJURE_ASSERT(onMainThread, "discard_main_thread_tasks called off the main thread");
    if (!onMainThread || !selects) {
        return 0;
    }
    // As everywhere in this queue, the lock is never held while code of the caller runs: the queue is taken
    // out, 'selects' chooses outside the lock, and the tasks that stay go back in front of whatever was posted
    // meanwhile. The dropped ones are destroyed when 'taken' goes, outside the lock too.
    main_thread_state &shared = state();
    std::vector<std::function<void()>> taken = {};
    {
        const std::scoped_lock lock(shared.queueMutex);
        taken.swap(shared.queue);
    }
    const auto firstDropped = std::stable_partition(
      taken.begin(),
      taken.end(),
      [&selects](const std::function<void()> &task) {
          return !selects(task);
      }
    );
    const usize dropped = static_cast<usize>(taken.end() - firstDropped);
    {
        const std::scoped_lock lock(shared.queueMutex);
        shared.queue.insert(
          shared.queue.begin(),
          std::make_move_iterator(taken.begin()),
          std::make_move_iterator(firstDropped)
        );
    }
    return dropped;
}

usize conjure::core::jobs::main_thread_queue_size() {
    main_thread_state &shared = state();
    const std::scoped_lock lock(shared.queueMutex);
    return shared.queue.size();
}
