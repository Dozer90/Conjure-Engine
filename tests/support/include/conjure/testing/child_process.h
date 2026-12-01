#pragma once

#include "conjure/core/process.h"
#include "conjure/core/types.h"

#include <filesystem>
#include <string>

// Helpers for tests that start a helper program as a child process and wait on the marker files it creates,
// shared by the core/system, module and engine suites (all three run conjure_process_child's "lock-hold" mode,
// tests/core/system/process_child.cpp). Times are measured on core::clock ticks: tests may not read the
// std::chrono clocks (tools/check_style.py).
//
//   result<process> holder = process::start(lock_hold_desc(childExecutable, lockPath, ready, release));
//   CONJURE_REQUIRE_OK(holder);
//   REQUIRE(wait_for_marker(ready, *holder, CHILD_READY_TIMEOUT_SECONDS));

namespace conjure::testing {

    /// <summary>
    /// How long a case waits for conjure_process_child to create its ready marker (wait_for_marker), in seconds.
    /// </summary>
    inline constexpr f64 CHILD_READY_TIMEOUT_SECONDS = 30.0;

    /// <summary>
    /// Seconds elapsed since 'startTicks', a core::ticks_now() reading.
    /// </summary>
    [[nodiscard]] f64 seconds_since(u64 startTicks);

    /// <summary>
    /// The path as UTF-8 text, the encoding core::process_desc takes for its executable and arguments.
    /// </summary>
    [[nodiscard]] std::string utf8_argument(const std::filesystem::path &path);

    /// <summary>
    /// Waits until 'running' created 'marker', a bounded spin that yields between looks. True once the marker
    /// exists; false when the child exited without creating it or 'timeoutSeconds' ran out.
    /// </summary>
    [[nodiscard]] bool wait_for_marker(
      const std::filesystem::path &marker,
      const core::process &running,
      f64 timeoutSeconds
    );

    /// <summary>
    /// A process_desc that runs 'childExecutable' (conjure_process_child) as "lock-hold &lt;lockPath&gt;
    /// &lt;ready&gt; &lt;release&gt;": the child holds the lock on 'lockPath', creates 'ready' once it holds it,
    /// and releases it and exits 0 once 'release' exists. The executable and arguments are UTF-8; the child reads
    /// its arguments back in its narrow native encoding.
    /// </summary>
    [[nodiscard]] core::process_desc lock_hold_desc(
      const std::filesystem::path &childExecutable,
      const std::filesystem::path &lockPath,
      const std::filesystem::path &ready,
      const std::filesystem::path &release
    );
}
