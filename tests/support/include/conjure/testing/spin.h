#pragma once

#include "conjure/core/types.h"

#include <thread>

namespace conjure::testing {

    /// <summary>
    /// Allow a busy test host time to schedule another job while bounding a wait for a missing signal.
    /// Only the signal orders the participants. The poll count measures no elapsed time.
    /// </summary>
    inline constexpr u32 DEFAULT_MAX_POLLS = 10'000'000;

    /// <summary>
    /// Returns true on the first successful poll, or false after at most maxPolls calls to ready.
    /// </summary>
    template <typename Predicate>
    [[nodiscard]] bool spin_until_polls(Predicate &&ready, u32 maxPolls = DEFAULT_MAX_POLLS) {
        for (u32 poll = 0; poll < maxPolls; ++poll) {
            if (ready()) {
                return true;
            }
            std::this_thread::yield();
        }
        return false;
    }
}
