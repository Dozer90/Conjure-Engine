#pragma once

#include "conjure/core/types.h"

namespace conjure::core::json::detail {

    inline thread_local u64 sEqualityKeyReads = 0;

    /// <summary>
    /// Test support. Counts key reads by value equality only on the calling thread.
    /// Key matching inside yyjson is not counted. The counter exists in every configuration,
    /// Distribution included: each comparison counts its reads locally and adds them here once,
    /// so it costs one thread_local add per comparison, not one per key.
    /// </summary>
    [[nodiscard]] inline u64 comparison_work() noexcept {
        return sEqualityKeyReads;
    }
}
