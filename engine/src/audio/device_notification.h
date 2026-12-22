#pragma once

#include "conjure/audio/audio_types.h"

#include "conjure/core/types.h"

#include <optional>

// What a device's own notifications say about its state, kept apart from miniaudio so that null_backend can
// report the same sequences and the engine's recovery is tested headless.

namespace conjure::audio::detail {

    enum class device_notification : u8 {
        STARTED,   // the device runs
        MOVED,     // the operating system moved the device or gave it back; it may not have been started yet
        STOPPED    // the device stopped, whoever asked for it
    };

    /// <summary>
    /// The state 'notification' leaves the backend in; nullopt leaves the state as it is. A move alone does not
    /// say that the device runs: WASAPI reports it before the device is started again, and reports nothing more
    /// when that start fails (#118). 'deviceRuns' is what the device itself says at that moment.
    /// </summary>
    [[nodiscard]] constexpr std::optional<device_state> state_after(
      device_notification notification,
      bool deviceRuns
    ) noexcept {
        switch (notification) {
            case device_notification::STARTED:
                return device_state::RUNNING;
            case device_notification::MOVED:
                return deviceRuns ? std::optional<device_state>(device_state::RUNNING) : std::nullopt;
            case device_notification::STOPPED:
                return device_state::LOST;
        }
        return std::nullopt;
    }
}
