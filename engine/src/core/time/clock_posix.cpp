// POSIX backend of steady_clock's sleep: nanosleep through std::this_thread::sleep_for, which Linux and macOS
// already wake within a fraction of a millisecond.

#include "core/time/clock_platform.h"

#include <chrono>
#include <thread>

namespace conjure::core::detail {

    void sleep_for_seconds(f64 seconds) {
        // One negated predicate so NaN returns at once with the zero and negative durations.
        if (!(seconds > 0.0)) {
            return;
        }
        std::this_thread::sleep_for(std::chrono::duration<f64>(seconds));
    }
}
