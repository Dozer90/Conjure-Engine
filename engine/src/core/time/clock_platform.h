#pragma once

// The operating-system half of steady_clock::sleep_until. Each platform has its own translation unit
// (clock_windows.cpp, clock_posix.cpp), chosen by this area's CMakeLists.txt.

#include "conjure/core/types.h"

namespace conjure::core::detail {

    /// <summary>
    /// Blocks the calling thread for about the given number of seconds with the finest wait the operating
    /// system offers, so the wake-up is not rounded up to a coarse scheduler tick. It may wake slightly early or
    /// late: steady_clock::sleep_until spins out the rest. Zero, negative and NaN durations return at once. The
    /// caller keeps each wait short (steady_clock caps one step at a second).
    /// </summary>
    void sleep_for_seconds(f64 seconds);
}
