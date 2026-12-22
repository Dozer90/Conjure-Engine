#include "conjure/testing/doctest.h"

#include "conjure/testing/assert_capture.h"

#include "conjure/core/jobs/dedicated_thread.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/jobs/main_thread.h"
#include "conjure/core/types.h"
#include "engine/main_thread_queue.h"

#include <atomic>
#include <functional>
#include <memory>
#include <stop_token>
#include <thread>
#include <utility>
#include <vector>

// main_thread_queue.h (docs/design/06_engine_loop.md 2.9 "post_to_main_thread", 6): tasks posted from
// workers run on the main thread in post order; a task posted during the drain waits for the next one.

using namespace conjure;
using namespace conjure::engine;

namespace {

    /// <summary>
    /// Calls 'atExit' when it is destroyed: what a queued task holds may use the queue as it goes.
    /// </summary>
    class queue_test_calls_when_destroyed final {
        private:
            std::function<void()> mAtExit = {};

        public:
            explicit queue_test_calls_when_destroyed(std::function<void()> atExit) :
                mAtExit(std::move(atExit)) {}
            ~queue_test_calls_when_destroyed() {
                mAtExit();
            }

            queue_test_calls_when_destroyed(const queue_test_calls_when_destroyed &) = delete;
            queue_test_calls_when_destroyed &operator=(const queue_test_calls_when_destroyed &) = delete;
    };

    /// <summary>
    /// A task of a type a test can look for in the queue: writes its number to 'order' when it runs.
    /// </summary>
    struct queue_test_numbered_task {
        std::vector<u32> *order = nullptr;
        u32 number = 0;

        void operator()() const {
            order->push_back(number);
        }
    };
}

TEST_SUITE("engine/main_thread_queue") {

    TEST_CASE("main_thread_queue - tasks from workers run on main in post order") {
        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = 4;
        CONJURE_REQUIRE_OK(jobs.start(desc));

        main_thread_queue queue = {};
        std::vector<u32> order = {};
        std::atomic<u32> posted = 0;
        for (u32 index = 0; index < 64; ++index) {
            const core::jobs::job_handle handle = jobs.schedule([&queue, &order, &posted, index]() {
                queue.post([&order, index]() {
                    CHECK(core::jobs::is_main_thread());
                    order.push_back(index);
                });
                posted.fetch_add(1, std::memory_order_relaxed);
            });
            // Waiting per job keeps the post order equal to the index order.
            jobs.wait(handle);
        }
        jobs.stop();

        CHECK(queue.pending_count() == 64);
        CHECK(queue.drain() == 64);
        CHECK(queue.pending_count() == 0);
        CHECK(queue.total_run() == 64);
        REQUIRE(order.size() == 64);
        for (u32 index = 0; index < 64; ++index) {
            CHECK(order[index] == index);
        }
    }

    TEST_CASE("main_thread_queue - a post during the drain is deferred to the next drain") {
        main_thread_queue queue = {};
        u32 runs = 0;
        queue.post([&queue, &runs]() {
            ++runs;
            CHECK(queue.is_draining());
            queue.post([&runs]() {
                ++runs;
            });
        });
        CHECK(queue.drain() == 1);
        CHECK(runs == 1);
        CHECK(queue.pending_count() == 1);
        CHECK(queue.drain() == 1);
        CHECK(runs == 2);
        CHECK(queue.drain() == 0);
    }

    TEST_CASE("main_thread_queue - clear drops pending tasks without running them") {
        main_thread_queue queue = {};
        u32 runs = 0;
        queue.post([&runs]() {
            ++runs;
        });
        queue.clear();
        CHECK(queue.pending_count() == 0);
        CHECK(queue.drain() == 0);
        CHECK(runs == 0);
    }

    TEST_CASE("regression - code sweep F582 clear destroys the tasks outside the lock, so what one holds may use "
              "the queue") {
        main_thread_queue queue = {};
        u32 runs = 0;
        usize pendingAtExit = 99;
        queue.post([held = std::make_shared<queue_test_calls_when_destroyed>([&queue, &runs, &pendingAtExit]() {
            pendingAtExit = queue.pending_count();
            queue.post([&runs]() {
                ++runs;
            });
        })]() {
            (void) held;
        });
        queue.clear();
        CHECK(pendingAtExit == 0);

        // The task posted from the destructor came after the clear took its tasks: it waits for the next one.
        CHECK(queue.pending_count() == 1);
        queue.clear();
        CHECK(queue.pending_count() == 0);
        CHECK(queue.drain() == 0);
        CHECK(runs == 0);
    }

    TEST_CASE("regression - code sweep F582 clear lets what a task holds join a thread that posts to the queue") {
        main_thread_queue queue = {};
        // The thread posts once it is asked to stop, and the destructor of dedicated_thread asks and then joins:
        // with the queue's lock held around it, the post could never get in.
        std::shared_ptr<core::jobs::dedicated_thread> poster = std::make_shared<core::jobs::dedicated_thread>(
          "late poster",
          [&queue](std::stop_token stop) {
              while (!stop.stop_requested()) {
                  std::this_thread::yield();
              }
              queue.post([]() {});
          }
        );
        queue.post([poster]() {});
        poster.reset();
        queue.clear();
        CHECK(queue.pending_count() == 1);
        queue.clear();
        CHECK(queue.pending_count() == 0);
    }

    TEST_CASE("main_thread_queue - discard drops the chosen tasks only and keeps the order of the others") {
        main_thread_queue queue = {};
        std::vector<u32> order = {};
        for (u32 number = 1; number <= 6; ++number) {
            queue.post(queue_test_numbered_task{&order, number});
        }
        queue.post([&order]() {
            order.push_back(7);
        });

        // Nothing chosen, nothing dropped.
        const usize none = queue.discard([](const std::function<void()> &) {
            return false;
        });
        CHECK(none == 0);
        CHECK(queue.pending_count() == 7);

        // The even numbers go. The lambda is a task of another type, and stays whatever it would write.
        const usize dropped = queue.discard([](const std::function<void()> &task) {
            const queue_test_numbered_task *numbered = task.target<queue_test_numbered_task>();
            return numbered != nullptr && numbered->number % 2 == 0;
        });
        CHECK(dropped == 3);
        CHECK(queue.pending_count() == 4);
        CHECK(queue.drain() == 4);
        CHECK(order == std::vector<u32>{1, 3, 5, 7});
    }

    TEST_CASE("main_thread_queue - discard destroys what it drops outside the lock, and leaves queued what a "
              "destructor posts") {
        main_thread_queue queue = {};
        u32 runs = 0;
        usize pendingAtExit = 99;
        queue.post([held = std::make_shared<queue_test_calls_when_destroyed>([&queue, &runs, &pendingAtExit]() {
            pendingAtExit = queue.pending_count();
            queue.post([&runs]() {
                ++runs;
            });
        })]() {
            (void) held;
        });
        const auto everything = [](const std::function<void()> &) {
            return true;
        };

        CHECK(queue.discard(everything) == 1);
        CHECK(pendingAtExit == 0);
        CHECK(queue.pending_count() == 1);
        CHECK(queue.discard(everything) == 1);
        CHECK(queue.pending_count() == 0);
        CHECK(runs == 0);
    }

    TEST_CASE("main_thread_queue - discard chooses outside the lock: the predicate may use the queue") {
        main_thread_queue queue = {};
        std::vector<u32> order = {};
        queue.post(queue_test_numbered_task{&order, 1});
        queue.post(queue_test_numbered_task{&order, 2});

        // The predicate asks the queue's size and posts: both take the queue's lock. What it posts queues
        // behind the task that stays, and is not offered to the predicate in this call.
        usize asked = 0;
        const usize dropped = queue.discard([&queue, &order, &asked](const std::function<void()> &task) {
            ++asked;
            (void) queue.pending_count();
            queue.post(queue_test_numbered_task{&order, 9});
            const queue_test_numbered_task *numbered = task.target<queue_test_numbered_task>();
            return numbered != nullptr && numbered->number == 1;
        });
        CHECK(dropped == 1);
        CHECK(asked == 2);
        CHECK(queue.pending_count() == 3);
        CHECK(queue.drain() == 3);
        CHECK(order == std::vector<u32>{2, 9, 9});
    }

    TEST_CASE("main_thread_queue - a nested drain asserts and runs nothing") {
        main_thread_queue queue = {};
        u32 inner = 0;
        queue.post([&queue, &inner]() {
            testing::expect_assert guard = {};
            inner = static_cast<u32>(queue.drain());
            CHECK(guard.count() == testing::expected_asserts(1));
        });
        CHECK(queue.drain() == 1);
        CHECK(inner == 0);
    }
}
