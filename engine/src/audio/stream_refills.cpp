#include "audio/stream_refills.h"

#include <chrono>
#include <mutex>

using namespace conjure;
using namespace conjure::audio::detail;

void refill_alarm::notify() {
    {
        const std::lock_guard lock(mGate);
        mPending = true;
    }
    mChanged.notify_one();
}

void refill_alarm::wait(u32 milliseconds) {
    std::unique_lock lock(mGate);
    const auto notified = [this]() {
        return mPending;
    };
    if (milliseconds == 0) {
        mChanged.wait(lock, notified);
    } else {
        mChanged.wait_for(lock, std::chrono::milliseconds(milliseconds), notified);
    }
    mPending = false;
}
