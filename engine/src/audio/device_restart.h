#pragma once

#include "audio/mixer.h"
#include "conjure/audio/audio_backend.h"
#include "conjure/audio/audio_device.h"

#include "conjure/core/result.h"

namespace conjure::audio::detail {

    /// <summary>
    /// Reopen the same backend after a loss or a change of output. The mixer and its stream
    /// producers survive the restart. A null stand-in keeps mixing through it without a gap.
    /// </summary>
    [[nodiscard]] inline core::result<void> restart_output(
      audio_backend &device,
      const backend_desc &desc,
      mixer *activeMixer
    ) {
        device.stop();
        if (activeMixer != nullptr) {
            activeMixer->interrupt_output();
        }
        return device.start(desc);
    }
}
