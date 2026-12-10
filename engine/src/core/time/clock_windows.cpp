// Windows backend of steady_clock's sleep. Sleep and std::this_thread::sleep_for wake on the system timer tick,
// which is 15.6 ms for a process that does not raise its timer resolution, unless Windows lets it share another
// process's raised resolution; nothing guarantees that. So a frame pacer's 14 ms wait could take two ticks and
// 60 Hz ran near 30 Hz (F230). A high-resolution waitable timer wakes within about half a millisecond whatever
// the system-wide resolution, and does not change it. Where the system refuses that timer (before Windows 10
// 1803), the wait raises the resolution to 1 ms around a plain Sleep instead.

#include "core/time/clock_platform.h"

#include <Windows.h>
#include <timeapi.h>

#include <algorithm>

namespace conjure::core::detail {

    namespace {
        // A waitable timer's due time counts 100 ns intervals; a negative due time is relative to now.
        constexpr f64 TIMER_INTERVALS_PER_SECOND = 1.0e7;

        constexpr f64 MILLISECONDS_PER_SECOND = 1000.0;

        // The resolution, in milliseconds, the fallback asks for while it sleeps.
        constexpr UINT FALLBACK_TIMER_PERIOD_MS = 1;

        // Returns false when the system has no high-resolution waitable timer, before anything has waited.
        bool wait_on_high_resolution_timer(f64 seconds) {
            // A timer per wait keeps no handle alive between calls and needs no per-thread state; one wait per
            // frame makes its cost (a few microseconds) negligible.
            HANDLE timer = CreateWaitableTimerExW(
              nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, SYNCHRONIZE | TIMER_MODIFY_STATE);
            if (timer == nullptr) {
                return false;
            }

            LARGE_INTEGER dueTime = {};
            dueTime.QuadPart = -std::max<LONGLONG>(1, static_cast<LONGLONG>(seconds * TIMER_INTERVALS_PER_SECOND));
            const bool armed = SetWaitableTimerEx(timer, &dueTime, 0, nullptr, nullptr, nullptr, 0) != FALSE;
            if (armed) {
                WaitForSingleObject(timer, INFINITE);
            }
            CloseHandle(timer);
            return armed;
        }

        void sleep_at_raised_resolution(f64 seconds) {
            // Sleep takes whole milliseconds; the caller's spin window covers the fraction cut off. A wait under
            // one millisecond returns at once without touching the timer resolution: Sleep(0) would not wait,
            // and the caller's loop would raise and restore the resolution on every pass until it starts to spin.
            const DWORD milliseconds = static_cast<DWORD>(seconds * MILLISECONDS_PER_SECOND);
            if (milliseconds == 0) {
                return;
            }
            const bool raised = timeBeginPeriod(FALLBACK_TIMER_PERIOD_MS) == TIMERR_NOERROR;
            Sleep(milliseconds);
            if (raised) {
                timeEndPeriod(FALLBACK_TIMER_PERIOD_MS);
            }
        }
    }

    void sleep_for_seconds(f64 seconds) {
        // One negated predicate so NaN returns at once with the zero and negative durations.
        if (!(seconds > 0.0)) {
            return;
        }
        if (wait_on_high_resolution_timer(seconds)) {
            return;
        }
        sleep_at_raised_resolution(seconds);
    }
}
