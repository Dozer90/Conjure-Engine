#pragma once

#include <ctime>

// Local broken-down time for the logger. The C library spells the thread-safe conversion
// differently per operating system, so each spelling lives in its own translation unit
// (local_time_windows.cpp, local_time_posix.cpp) and CMake picks one.

namespace conjure::core::detail {

    /// <summary>
    /// Local broken-down time of 'seconds' into 'local'; the per-OS backends wrap localtime_s /
    /// localtime_r. False, with 'local' left as it was, when the C library refuses the time (the
    /// Windows runtime refuses one before the epoch). Thread-safe.
    /// </summary>
    [[nodiscard]] bool local_time_of(std::time_t seconds, std::tm &local) noexcept;
}
