#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/assert_capture.h"

#include "jobs_test_support.h"

#include "conjure/core/jobs/dedicated_thread.h"
#include "conjure/core/jobs/main_thread.h"

#include <atomic>
#include <functional>
#include <memory>
#include <thread>
#include <vector>

using namespace conjure;
using namespace conjure::core;
using namespace conjure::core::jobs;

namespace {
    // The queue is process-wide; every test leaves it empty so cases stay independent.
    void drain_everything() {
        set_main_thread();
        while (drain_main_thread_queue() > 0) {
        }
    }

    // Posts a task that counts into 'runs' when it is destroyed: what a queued task holds may use the queue as it
    // goes.
    class posts_when_destroyed final {
        private:
            int *mRuns = nullptr;

        public:
            explicit posts_when_destroyed(int &runs) :
                mRuns(&runs) {}
            ~posts_when_destroyed() {
                int *runs = mRuns;
                post_to_main_thread([runs] {
                    ++*runs;
                });
            }

            posts_when_destroyed(const posts_when_destroyed &) = delete;
            posts_when_destroyed &operator=(const posts_when_destroyed &) = delete;
    };

    // A task of a type a test can look for in the queue: writes its number to 'order' when it runs.
    struct main_thread_test_numbered_task {
        std::vector<int> *order = nullptr;
        int number = 0;

        void operator()() const {
            order->push_back(number);
        }
    };
}

TEST_SUITE("core/main_thread") {

    /*-----------------------------------------------------------------------*/
    // Identity

    TEST_CASE("main_thread - set_main_thread designates the calling thread") {
        set_main_thread();

        CHECK(is_main_thread());
        CHECK(main_thread_id() == std::this_thread::get_id());
    }

    TEST_CASE("main_thread - other threads are not the main thread") {
        set_main_thread();
        std::atomic<bool> otherIsMain = true;
        std::thread::id otherId = {};

        {
            dedicated_thread probe("probe", [&otherIsMain, &otherId](std::stop_token) {
                otherIsMain.store(is_main_thread());
                otherId = std::this_thread::get_id();
            });
        }

        CHECK_FALSE(otherIsMain.load());
        CHECK(otherId != main_thread_id());
        CHECK(is_main_thread());
    }

    TEST_CASE("main_thread - the first thread to ask becomes the main thread when none is designated") {
        reset_main_thread();
        CHECK(main_thread_id() == std::thread::id());

        std::atomic<bool> claimed = false;
        std::thread::id claimant = {};
        {
            dedicated_thread probe("claimant", [&claimed, &claimant](std::stop_token) {
                claimed.store(is_main_thread());
                claimant = std::this_thread::get_id();
            });
        }

        CHECK(claimed.load());
        CHECK(main_thread_id() == claimant);
        CHECK_FALSE(is_main_thread());

        // Designation moves back to this thread explicitly.
        set_main_thread();
        CHECK(is_main_thread());
    }

    TEST_CASE("main_thread - when several threads ask at once, exactly one becomes the main thread [parallel]") {
        constexpr int THREAD_COUNT = 8;
        constexpr int ROUND_COUNT = 100;
        int roundsWithOneClaim = 0;
        int roundsWithOneAnswer = 0;

        for (int round = 0; round < ROUND_COUNT; ++round) {
            reset_main_thread();
            std::atomic<bool> go = false;
            std::atomic<int> waiting = 0;
            std::atomic<int> claimed = 0;
            std::atomic<int> agreed = 0;
            {
                std::vector<dedicated_thread> askers = {};
                for (int thread = 0; thread < THREAD_COUNT; ++thread) {
                    askers.emplace_back("asker", [&go, &waiting, &claimed, &agreed](std::stop_token stop) {
                        waiting.fetch_add(1);
                        // The stop request ends the wait when the case fails before it releases the askers.
                        while (!go.load() && !stop.stop_requested()) {
                            std::this_thread::yield();
                        }
                        const bool isMain = is_main_thread();
                        if (isMain) {
                            claimed.fetch_add(1);
                        }
                        // Whoever won, every thread reads the same answer from then on.
                        if (isMain == (main_thread_id() == std::this_thread::get_id())) {
                            agreed.fetch_add(1);
                        }
                    });
                }
                // Released together, so that the askers meet at the unclaimed designation.
                REQUIRE(testing::spin_until([&waiting] { return waiting.load() == THREAD_COUNT; }));
                go.store(true);
            }
            roundsWithOneClaim += claimed.load() == 1 ? 1 : 0;
            roundsWithOneAnswer += agreed.load() == THREAD_COUNT ? 1 : 0;
        }

        CHECK(roundsWithOneClaim == ROUND_COUNT);
        CHECK(roundsWithOneAnswer == ROUND_COUNT);
        CHECK_FALSE(is_main_thread());

        // Designation moves back to this thread explicitly.
        set_main_thread();
        CHECK(is_main_thread());
    }

    TEST_CASE("main_thread - set_main_thread can move the designation between threads") {
        set_main_thread();
        {
            dedicated_thread taker("taker", [](std::stop_token) {
                set_main_thread();
            });
        }
        CHECK_FALSE(is_main_thread());

        set_main_thread();
        CHECK(is_main_thread());
    }

    TEST_CASE("main_thread - constructing the first job system claims the main thread when none is designated") {
        reset_main_thread();
        {
            const job_system system = {};
        }
        CHECK(is_main_thread());
        CHECK(main_thread_id() == std::this_thread::get_id());
    }

    TEST_CASE("main_thread - constructing a job system does not steal an existing designation") {
        set_main_thread();
        const std::thread::id mainId = std::this_thread::get_id();
        {
            dedicated_thread builder("builder", [](std::stop_token) {
                const job_system system = {};
            });
        }
        CHECK(main_thread_id() == mainId);
        CHECK(is_main_thread());
    }

    /*-----------------------------------------------------------------------*/
    // Queue

    TEST_CASE("main_thread - posted tasks run once, in order, on the next drain") {
        drain_everything();
        std::vector<int> order = {};

        for (int index = 0; index < 5; ++index) {
            post_to_main_thread([&order, index] {
                order.push_back(index);
            });
        }
        CHECK(main_thread_queue_size() == 5);

        CHECK(drain_main_thread_queue() == 5);
        const std::vector<int> expected = {0, 1, 2, 3, 4};
        CHECK(order == expected);
        CHECK(main_thread_queue_size() == 0);

        CHECK(drain_main_thread_queue() == 0);
        CHECK(order.size() == 5);
    }

    TEST_CASE("main_thread - tasks posted during a drain run on the next drain") {
        drain_everything();
        int outerRuns = 0;
        int innerRuns = 0;

        post_to_main_thread([&outerRuns, &innerRuns] {
            ++outerRuns;
            post_to_main_thread([&innerRuns] {
                ++innerRuns;
            });
        });

        CHECK(drain_main_thread_queue() == 1);
        CHECK(outerRuns == 1);
        CHECK(innerRuns == 0);
        CHECK(main_thread_queue_size() == 1);

        CHECK(drain_main_thread_queue() == 1);
        CHECK(innerRuns == 1);
        CHECK(main_thread_queue_size() == 0);
    }

    TEST_CASE("main_thread - posting after a drain reuses the queue's capacity") {
        drain_everything();
        int runs = 0;
        post_to_main_thread([&runs] {
            ++runs;
        });
        CHECK(drain_main_thread_queue() == 1);

        // The drain hands its emptied buffer back, so the next post finds room without allocating.
        CONJURE_CHECK_NO_ALLOCATIONS(post_to_main_thread([&runs] {
            ++runs;
        }));
        CHECK(drain_main_thread_queue() == 1);
        CHECK(runs == 2);
    }

    TEST_CASE("main_thread - draining an empty queue returns zero") {
        drain_everything();
        CHECK(drain_main_thread_queue() == 0);
        CHECK(main_thread_queue_size() == 0);
    }

    TEST_CASE("main_thread - posting an empty task asserts and is dropped") {
        drain_everything();
        testing::expect_assert asserts = {};

        post_to_main_thread(std::function<void()>());

        CHECK(asserts.count() == testing::expected_asserts(1));
        CHECK(main_thread_queue_size() == 0);
        CHECK(drain_main_thread_queue() == 0);
    }

    TEST_CASE("main_thread - draining off the main thread asserts, runs nothing and leaves the tasks queued") {
        drain_everything();
        testing::expect_assert asserts = {};
        std::atomic<int> ran = 0;
        std::atomic<usize> drained = 99;
        post_to_main_thread([&ran] {
            ran.fetch_add(1);
        });

        {
            dedicated_thread wrong("wrong-thread", [&drained](std::stop_token) {
                drained.store(drain_main_thread_queue());
            });
        }

        CHECK(asserts.count() == testing::expected_asserts(1));
        CHECK(drained.load() == 0);
        CHECK(ran.load() == 0);
        CHECK(main_thread_queue_size() == 1);
        CHECK(is_main_thread());

        // The task is still there for the real main thread.
        CHECK(drain_main_thread_queue() == 1);
        CHECK(ran.load() == 1);
        CHECK(main_thread_queue_size() == 0);
    }

    TEST_CASE("main_thread - draining before a main thread is designated asserts and does not claim it") {
        drain_everything();
        reset_main_thread();
        testing::expect_assert asserts = {};
        std::atomic<int> ran = 0;
        std::atomic<usize> drained = 99;
        post_to_main_thread([&ran] {
            ran.fetch_add(1);
        });

        {
            dedicated_thread probe("probe", [&drained](std::stop_token) {
                drained.store(drain_main_thread_queue());
            });
        }

        CHECK(asserts.count() == testing::expected_asserts(1));
        CHECK(drained.load() == 0);
        CHECK(ran.load() == 0);
        CHECK(main_thread_id() == std::thread::id());
        CHECK(main_thread_queue_size() == 1);

        set_main_thread();
        CHECK(drain_main_thread_queue() == 1);
        CHECK(ran.load() == 1);
    }

    TEST_CASE("main_thread - clear_main_thread_queue drops the queued tasks without running them and returns their "
              "count") {
        drain_everything();
        int ran = 0;
        for (int index = 0; index < 3; ++index) {
            post_to_main_thread([&ran] {
                ++ran;
            });
        }

        CHECK(clear_main_thread_queue() == 3);
        CHECK(main_thread_queue_size() == 0);
        CHECK(drain_main_thread_queue() == 0);
        CHECK(ran == 0);

        // Nothing is left to drop, and the queue goes on working.
        CHECK(clear_main_thread_queue() == 0);
        post_to_main_thread([&ran] {
            ++ran;
        });
        CHECK(drain_main_thread_queue() == 1);
        CHECK(ran == 1);
    }

    TEST_CASE("main_thread - clear_main_thread_queue also drops a task that the destructor of a dropped one posts") {
        drain_everything();
        int runs = 0;
        post_to_main_thread([held = std::make_shared<posts_when_destroyed>(runs)] {
            (void) held;
        });

        // The destructor posts, which takes the lock the clear took the queue under: the tasks are destroyed
        // outside that lock. What it posted came after the clear had taken the queue, and is dropped as well, so
        // nothing is left for a later drain to run.
        CHECK(clear_main_thread_queue() == 2);
        CHECK(main_thread_queue_size() == 0);
        CHECK(drain_main_thread_queue() == 0);
        CHECK(runs == 0);
    }

    TEST_CASE("main_thread - clearing off the main thread asserts, drops nothing and leaves the tasks queued") {
        drain_everything();
        testing::expect_assert asserts = {};
        std::atomic<int> ran = 0;
        std::atomic<usize> dropped = 99;
        post_to_main_thread([&ran] {
            ran.fetch_add(1);
        });

        {
            dedicated_thread wrong("wrong-thread", [&dropped](std::stop_token) {
                dropped.store(clear_main_thread_queue());
            });
        }

        CHECK(asserts.count() == testing::expected_asserts(1));
        CHECK(dropped.load() == 0);
        CHECK(main_thread_queue_size() == 1);
        CHECK(is_main_thread());

        // The task is still there for the real main thread.
        CHECK(drain_main_thread_queue() == 1);
        CHECK(ran.load() == 1);
    }

    TEST_CASE("main_thread - discard_main_thread_tasks drops the chosen tasks only and keeps the order of the "
              "others") {
        drain_everything();
        std::vector<int> order = {};
        for (int number = 1; number <= 6; ++number) {
            post_to_main_thread(main_thread_test_numbered_task{&order, number});
        }
        post_to_main_thread([&order] {
            order.push_back(7);
        });

        // Nothing chosen, nothing dropped.
        const usize none = discard_main_thread_tasks([](const std::function<void()> &) {
            return false;
        });
        CHECK(none == 0);
        CHECK(main_thread_queue_size() == 7);

        // The even numbers go. The lambda is a task of another type, and stays whatever it would write.
        const usize dropped = discard_main_thread_tasks([](const std::function<void()> &task) {
            const main_thread_test_numbered_task *numbered = task.target<main_thread_test_numbered_task>();
            return numbered != nullptr && numbered->number % 2 == 0;
        });
        CHECK(dropped == 3);
        CHECK(main_thread_queue_size() == 4);
        CHECK(drain_main_thread_queue() == 4);
        CHECK(order == std::vector<int>{1, 3, 5, 7});
    }

    TEST_CASE("main_thread - discard_main_thread_tasks leaves queued what the destructor of a dropped task posts") {
        drain_everything();
        int runs = 0;
        post_to_main_thread([held = std::make_shared<posts_when_destroyed>(runs)] {
            (void) held;
        });
        const auto everything = [](const std::function<void()> &) {
            return true;
        };

        // The destructor posts, which takes the lock the tasks were chosen under: they are destroyed outside it.
        // What it posted was not looked at, and is there for the caller's next call.
        CHECK(discard_main_thread_tasks(everything) == 1);
        CHECK(main_thread_queue_size() == 1);
        CHECK(discard_main_thread_tasks(everything) == 1);
        CHECK(main_thread_queue_size() == 0);
        CHECK(discard_main_thread_tasks(everything) == 0);
        CHECK(runs == 0);
    }

    TEST_CASE("main_thread - discard_main_thread_tasks chooses outside the lock: the predicate may use the queue") {
        drain_everything();
        std::vector<int> order = {};
        post_to_main_thread(main_thread_test_numbered_task{&order, 1});
        post_to_main_thread(main_thread_test_numbered_task{&order, 2});

        // The predicate asks the queue's size and posts: both take the queue's lock. What it posts queues
        // behind the task that stays, and is not offered to the predicate in this call.
        usize asked = 0;
        const usize dropped = discard_main_thread_tasks([&order, &asked](const std::function<void()> &task) {
            ++asked;
            (void) main_thread_queue_size();
            post_to_main_thread(main_thread_test_numbered_task{&order, 9});
            const main_thread_test_numbered_task *numbered = task.target<main_thread_test_numbered_task>();
            return numbered != nullptr && numbered->number == 1;
        });
        CHECK(dropped == 1);
        CHECK(asked == 2);
        CHECK(main_thread_queue_size() == 3);
        CHECK(drain_main_thread_queue() == 3);
        CHECK(order == std::vector<int>{2, 9, 9});
    }

    TEST_CASE("main_thread - discarding off the main thread asserts, drops nothing and leaves the tasks queued") {
        drain_everything();
        testing::expect_assert asserts = {};
        std::atomic<int> ran = 0;
        std::atomic<usize> dropped = 99;
        post_to_main_thread([&ran] {
            ran.fetch_add(1);
        });

        {
            dedicated_thread wrong("wrong-thread", [&dropped](std::stop_token) {
                dropped.store(discard_main_thread_tasks([](const std::function<void()> &) {
                    return true;
                }));
            });
        }

        CHECK(asserts.count() == testing::expected_asserts(1));
        CHECK(dropped.load() == 0);
        CHECK(main_thread_queue_size() == 1);
        CHECK(drain_main_thread_queue() == 1);
        CHECK(ran.load() == 1);
    }

    TEST_CASE("main_thread - workers can post to the main thread [parallel]") {
        CONJURE_JOBS_WORKER_SUBCASES(workers);
        drain_everything();
        testing::scoped_job_system fixture(workers);
        constexpr int JOB_COUNT = 300;
        std::atomic<int> postedByNonMain = 0;
        std::atomic<int> executed = 0;

        for (int index = 0; index < JOB_COUNT; ++index) {
            static_cast<void>(fixture->schedule([&postedByNonMain, &executed] {
                if (!is_main_thread()) {
                    postedByNonMain.fetch_add(1);
                }
                post_to_main_thread([&executed] {
                    CHECK(is_main_thread());
                    executed.fetch_add(1);
                });
            }));
        }
        // Wait without helping: under CTest every case starts in a fresh process whose workers are
        // still waking up, and wait_idle() would let the main thread run every job itself.
        CHECK(testing::spin_until([] { return main_thread_queue_size() == JOB_COUNT; }));
        fixture->wait_idle();

        CHECK(main_thread_queue_size() == JOB_COUNT);
        CHECK(executed.load() == 0);
        CHECK(drain_main_thread_queue() == JOB_COUNT);
        CHECK(executed.load() == JOB_COUNT);
        if (workers == 0) {
            CHECK(postedByNonMain.load() == 0);
        } else {
            // Jobs the main thread helped with inside wait_idle() were posted from the main thread.
            const u64 helped = fixture->stats().helped;
            CHECK(postedByNonMain.load() > 0);
            CHECK(static_cast<u64>(postedByNonMain.load()) + helped == JOB_COUNT);
        }
    }

    TEST_CASE("main_thread - posting from many threads at once loses nothing") {
        drain_everything();
        constexpr int THREAD_COUNT = 8;
        constexpr int POSTS_PER_THREAD = 250;
        std::atomic<int> executed = 0;

        {
            std::vector<dedicated_thread> posters = {};
            for (int thread = 0; thread < THREAD_COUNT; ++thread) {
                posters.emplace_back("poster", [&executed](std::stop_token) {
                    for (int index = 0; index < POSTS_PER_THREAD; ++index) {
                        post_to_main_thread([&executed] {
                            executed.fetch_add(1);
                        });
                    }
                });
            }
        }

        CHECK(main_thread_queue_size() == THREAD_COUNT * POSTS_PER_THREAD);
        CHECK(drain_main_thread_queue() == THREAD_COUNT * POSTS_PER_THREAD);
        CHECK(executed.load() == THREAD_COUNT * POSTS_PER_THREAD);
    }
}
