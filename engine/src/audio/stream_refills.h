#pragma once

#include "audio/stream_slot.h"

#include "conjure/core/jobs/dedicated_thread.h"
#include "conjure/core/types.h"

#include <condition_variable>
#include <mutex>
#include <span>
#include <stop_token>

namespace conjure::audio::detail {

    /// <summary>
    /// A wake-up is remembered even if it arrives while the producer is scanning the streams.
    /// Only the owner and the producer use this signal. The mixer never takes a lock or signals.
    /// </summary>
    class refill_alarm {
        private:
            std::mutex mGate = {};
            std::condition_variable mChanged = {};
            bool mPending = false;

        public:
            /// <summary>
            /// Wake the producer on registration, withdrawal or shutdown.
            /// </summary>
            void notify();

            /// <summary>
            /// Wait for a notification or the next scan. Zero parks until notified.
            /// </summary>
            void wait(u32 milliseconds);
    };

    /// <summary>
    /// Live playback must progress while a scene load holds every worker and the game loop.
    /// The alarm supplies the wait for the device's clock. Priming and long seeks stay on jobs.
    /// </summary>
    template <typename Alarm>
    class stream_refills {
        private:
            static constexpr u32 SCAN_INTERVAL_MS = 10;
            std::span<stream_slot> mStreams = {};
            Alarm &mAlarm;
            core::jobs::dedicated_thread mThread;

        public:
            stream_refills(std::span<stream_slot> streams, Alarm &alarm) :
                mStreams(streams),
                mAlarm(alarm),
                mThread("audio-refill", [this](std::stop_token stop) {
                    run(stop);
                }) {}

            ~stream_refills() {
                mThread.request_stop();
                mAlarm.notify();
                mThread.join();
                for (stream_slot &stream : mStreams) {
                    stream.withdraw_refills();
                }
            }

            stream_refills(const stream_refills &) = delete;
            stream_refills &operator=(const stream_refills &) = delete;

        public:
            /// <summary>
            /// Start maintaining this stream before the mixer starts or resumes it.
            /// </summary>
            void attach(stream_slot &stream) {
                stream.register_refills();
                mAlarm.notify();
            }

            /// <summary>
            /// Stop new refills without waiting on the main thread for a chunk in progress.
            /// </summary>
            void detach(stream_slot &stream) {
                if (stream.registered()) {
                    stream.withdraw_refills();
                    mAlarm.notify();
                }
            }

        private:
            void run(std::stop_token stop) {
                while (!stop.stop_requested()) {
                    bool active = false;
                    bool again = false;
                    for (stream_slot &stream : mStreams) {
                        if (stop.stop_requested()) {
                            return;
                        }
                        if (!stream.registered()) {
                            continue;
                        }
                        active = true;
                        if (stream.try_begin_refill()) {
                            // Do not short-circuit later streams when an earlier one needs more.
                            if (stream.refill_chunk()) {
                                again = true;
                            }
                        }
                    }
                    if (!again) {
                        mAlarm.wait(active ? SCAN_INTERVAL_MS : 0);
                    }
                }
            }
    };
}
