// The checked fixture used by the headless engine tests. Time a complete construction after the
// first start in this process, with shutdown and the fixture's checks outside each sample.
#include "conjure/testing/doctest.h"
#include "conjure/testing/headless_engine.h"

#include "conjure/bench/benchmark.h"
#include "conjure/core/log.h"
#include "conjure/core/types.h"

#include <algorithm>
#include <atomic>
#include <memory>
#include <optional>
#include <thread>

using namespace conjure;

CONJURE_BENCHMARK(engine.headless_engine_construct) {
    // Match test_main's automatic worker count. An explicit --threads still wins.
    context.set_default_job_thread_count(std::clamp<u32>(std::thread::hardware_concurrency(), 2, 8));
    context.set_items(1);

    // The benchmark has its own main. Give the fixture's REQUIRE and memory guard a doctest
    // handler. Its shutdown FAIL_CHECK is a message, so also watch for the errors that cause
    // it. Neither callback retains allocations across the fixture's memory check.
    static std::atomic<bool> checkFailed = false;
    checkFailed.store(false);
    doctest::Context checks{};
    checks.setAsDefaultForAssertsOutOfTestCases();
    checks.setAssertHandler([](const doctest::AssertData &) { checkFailed.store(true); });
    const auto errors = std::make_shared<core::callback_log_sink>([](const core::log_message &message) {
        if (message.level >= core::log_level::ERR) {
            checkFailed.store(true);
        }
    });
    core::log::add_sink(errors);

    std::optional<testing::headless_engine> engine = {};
    context.measure_fastest(
      3, 10,
      [&]() {
          testing::headless_engine_options options = {};
          options.enableRenderer = false;
          options.enableAudio = false;
          options.jobThreadCount = context.job_thread_count();
          try {
              engine.emplace(options);
          } catch (const doctest::detail::TestFailureException &) {
              checkFailed.store(true);
          }
      },
      [&]() {
          engine.reset();
          if (checkFailed.load()) {
              context.fail("headless_engine construction, shutdown or fixture check failed");
          }
      }
    );
    core::log::remove_sink(errors);
}
