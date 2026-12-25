#pragma once

#include "conjure/audio/audio_types.h"

#include "conjure/core/types.h"

#include <algorithm>

// Tells a device that stopped without saying so from one that plays. miniaudio leaves its stopped notification out
// when the system refuses to stop the device, as it can after an unplug, and on ALSA its thread can go on for ever
// without an output (#414). Kept apart from miniaudio so that the rule is tested without a device.

namespace conjure::audio::detail {

    class device_watch {
        public:
            /// <summary>
            /// How long a running device may go without a call before it counts as lost. The longest pauses of a
            /// healthy one are far below this.
            /// </summary>
            static constexpr f32 QUIET_LIMIT_SECONDS = 3.0f;

            /// <summary>
            /// The most one update counts for. After a long frame, or a computer that slept, the device gets a few
            /// more updates to call.
            /// </summary>
            static constexpr f32 MAX_STEP_SECONDS = 0.25f;

        private:
            u32 mCalls = 0;
            f32 mQuietSeconds = 0.0f;

        public:
            /// <summary>
            /// One update: 'calls' is how often the device has asked for sound so far (it may wrap), 'deltaSeconds'
            /// the time since the last update, 'periodSeconds' how much sound one call asks for. True when the
            /// device should count as lost: it is RUNNING and has not called for QUIET_LIMIT_SECONDS, or for four
            /// periods when that is longer. A call and any other state start the count again.
            /// </summary>
            [[nodiscard]] constexpr bool fell_silent(
              u32 calls,
              f32 deltaSeconds,
              f32 periodSeconds,
              device_state state
            ) noexcept {
                if (state != device_state::RUNNING || calls != mCalls) {
                    mCalls = calls;
                    mQuietSeconds = 0.0f;
                    return false;
                }
                if (deltaSeconds > 0.0f) {
                    mQuietSeconds += std::min(deltaSeconds, MAX_STEP_SECONDS);
                }
                return mQuietSeconds >= std::max(QUIET_LIMIT_SECONDS, 4.0f * periodSeconds);
            }
    };
}
