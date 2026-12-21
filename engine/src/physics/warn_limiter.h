#pragma once

#include "conjure/core/types.h"

namespace conjure::physics {

    /// <summary>
    /// Logs the first eight occurrences of a diagnostic and every 1024th occurrence thereafter.
    /// </summary>
    struct warn_limiter {
        u32 occurrences = 0;

        [[nodiscard]] bool should_log() noexcept {
            ++occurrences;
            return occurrences <= 8 || (occurrences % 1024) == 0;
        }
    };
}
